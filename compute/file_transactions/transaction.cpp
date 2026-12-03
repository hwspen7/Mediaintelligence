#include "file_transactions/transaction.hpp"
#ifdef MEDIA_ENABLE_FAULT_FIXTURES
#include "system_security/io_faults.hpp"
#endif
#include "file_transactions/recovery_request.hpp"
#include "system_security/private_workspace.hpp"
#include "system_security/journal_protection.hpp"
#include "system_security/mutation_gate.hpp"
#include "file_transactions/transfer.hpp"
#include "execution_runtime/platform_resources.hpp"
#include "execution_runtime/resource_budget.hpp"
#include "file_transactions/batch_rename.hpp"
#include "system_security/path_policy.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <map>
#include <locale>
#include <set>
#include <sstream>
#include <string_view>
#include <stdexcept>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <aclapi.h>
#endif

namespace fs = std::filesystem;
namespace media {
#ifdef _WIN32
namespace {
constexpr std::size_t max_journal = 65536;
[[noreturn]] void fail_os(const char* message) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), message);
}
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE h) : value(h) {}
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(other.value) { other.value = INVALID_HANDLE_VALUE; }
};
Handle opened(HANDLE h, const char* message) {
    if (h == INVALID_HANDLE_VALUE) fail_os(message);
    return Handle(h);
}
FileIdentity query(HANDLE handle, bool reject_aliases) {
    FILE_ID_INFO id{};
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    if (!GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)) ||
        !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) ||
        !GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard)))
        fail_os("Query file identity");
    if (standard.Directory || standard.DeletePending || standard.EndOfFile.QuadPart < 0 ||
        (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        (reject_aliases && standard.NumberOfLinks != 1))
        throw std::runtime_error("Unsafe file or hardlink alias");
    FileIdentity result;
    result.volume = id.VolumeSerialNumber;
    std::memcpy(result.object.data(), id.FileId.Identifier, result.object.size());
    result.size = static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
    result.modified = basic.LastWriteTime.QuadPart;
    result.changed = basic.ChangeTime.QuadPart;
    return result;
}
bool path_equal(const fs::path& a, const fs::path& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}
fs::path safe_absolute(const fs::path& input) {
    const auto path = checked_absolute_path(input);
    const auto drive = path.root_name().native();
    if (drive.size() != 2 || drive[1] != L':' ||
        !((drive[0] >= L'A' && drive[0] <= L'Z') || (drive[0] >= L'a' && drive[0] <= L'z')) ||
        !path.has_root_directory() || !path.has_filename())
        throw std::runtime_error("Only local drive paths are supported");
    for (const auto& part : path.relative_path())
        if (!valid_windows_filename(part)) throw std::runtime_error("Invalid path component");
    return path;
}
std::vector<Handle> lock_parents(const fs::path& parent) {
    const auto root = parent.root_path();
    if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED)
        throw std::runtime_error("Only fixed local drives are supported");
    wchar_t filesystem[32]{};
    if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr,
                               filesystem, static_cast<DWORD>(std::size(filesystem))))
        fail_os("Query volume");
    if (CompareStringOrdinal(filesystem, -1, L"NTFS", -1, TRUE) != CSTR_EQUAL)
        throw std::runtime_error("Only NTFS is supported for journaled rename");
    std::vector<Handle> locks;
    const auto lock = [&](const fs::path& directory) {
        auto h = opened(CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr),
            "Open directory");
        FILE_BASIC_INFO info{};
        if (!GetFileInformationByHandleEx(h.value, FileBasicInfo, &info, sizeof(info)))
            fail_os("Query directory");
        if (!(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Unsafe directory");
        locks.push_back(std::move(h));
    };
    lock(root);
    auto current = root;
    for (const auto& part : parent.relative_path()) {
        current /= part;
        lock(current);
    }
    return locks;
}
std::string hex_bytes(const unsigned char* bytes, std::size_t count) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(count * 2);
    for (std::size_t i = 0; i < count; ++i) {
        result.push_back(hex[bytes[i] >> 4]);
        result.push_back(hex[bytes[i] & 15]);
    }
    return result;
}
std::string hex_name(const fs::path& name) {
    const auto u8 = name.u8string();
    return hex_bytes(reinterpret_cast<const unsigned char*>(u8.data()), u8.size());
}
std::vector<unsigned char> unhex(const std::string& text) {
    if (text.empty() || text.size() % 2 != 0) throw std::runtime_error("Invalid hexadecimal field");
    const auto nibble = [](char c) -> unsigned {
        if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
        if (c >= 'a' && c <= 'f') return static_cast<unsigned>(c - 'a' + 10);
        throw std::runtime_error("Invalid hexadecimal digit");
    };
    std::vector<unsigned char> bytes;
    bytes.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2)
        bytes.push_back(static_cast<unsigned char>(nibble(text[i]) * 16 + nibble(text[i+1])));
    return bytes;
}
fs::path decode_name(const std::string& text) {
    const auto bytes = unhex(text);
    const auto* begin = reinterpret_cast<const char8_t*>(bytes.data());
    const fs::path result(std::u8string(begin, begin + bytes.size()));
    if (!valid_windows_filename(result)) throw std::runtime_error("Invalid journal filename");
    return result;
}
std::uint32_t checksum(std::string_view bytes) {
    std::uint32_t crc = 0xffffffffu;
    for (const unsigned char c : bytes) {
        crc ^= c;
        for (unsigned i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
[[maybe_unused]] std::string encode(const RenameEntry& entry) {
    std::ostringstream out;
    out << "MEDIA_RENAME_INTENT\n" << hex_name(entry.source.filename()) << '\n'
        << hex_name(entry.destination.filename()) << '\n' << entry.identity.volume << '\n'
        << hex_bytes(entry.identity.object.data(), entry.identity.object.size()) << '\n'
        << entry.identity.size << '\n' << entry.identity.modified << '\n'
        << entry.identity.changed << '\n';
    const auto body = out.str();
    return body + std::to_string(checksum(body)) + "\n";
}
RenameEntry decode(const fs::path& journal, const std::string& data) {
    const auto end = data.size();
    if (end < 2 || data.back() != '\n') throw std::runtime_error("Incomplete intent");
    const auto split = data.rfind('\n', end - 2);
    if (split == std::string::npos) throw std::runtime_error("Missing checksum");
    const auto body = data.substr(0, split + 1);
    if (data.substr(split + 1) != std::to_string(checksum(body)) + "\n")
        throw std::runtime_error("Intent checksum mismatch");
    std::istringstream in(body);
    std::string magic, a, b, object;
    RenameEntry entry;
    if (!(in >> magic >> a >> b >> entry.identity.volume >> object >>
          entry.identity.size >> entry.identity.modified >> entry.identity.changed) ||
        magic != "MEDIA_RENAME_INTENT")
        throw std::runtime_error("Invalid intent");
    std::string extra;
    if (in >> extra) throw std::runtime_error("Unexpected journal fields");
    const auto bytes = unhex(object);
    if (bytes.size() != entry.identity.object.size()) throw std::runtime_error("Invalid file identifier");
    std::copy(bytes.begin(), bytes.end(), entry.identity.object.begin());
    entry.source = journal.parent_path() / decode_name(a);
    entry.destination = journal.parent_path() / decode_name(b);
    if (path_equal(entry.source, entry.destination) ||
        path_equal(entry.source, journal) || path_equal(entry.destination, journal) ||
        entry.source.extension() != entry.destination.extension())
        throw std::runtime_error("Invalid rename intent");
    if (encode(entry) != data) throw std::runtime_error("Noncanonical intent");
    return entry;
}
Handle write_intent(const fs::path& path, const std::string& plaintext) {
    const auto content = protect_journal(path, plaintext);
    auto h = opened(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr), "Create exclusive intent");
    DWORD count{};
    if (!WriteFile(h.value, content.data(), static_cast<DWORD>(content.size()), &count, nullptr))
        fail_os("Write intent");
    if (count != content.size()) throw std::runtime_error("Short intent write");
    if (!FlushFileBuffers(h.value)) fail_os("Flush intent");
    return h;
}
std::string read_intent(const fs::path& path) {
    FileReader reader(path);
    const auto before = reader.identity();
    if (before.size == 0 || before.size > journal_envelope_limit) throw std::runtime_error("Invalid intent size");
    std::string data(static_cast<std::size_t>(before.size), '\0');
    std::size_t total = 0;
    auto bytes = std::as_writable_bytes(std::span(data));
    while (total < data.size()) {
        const auto count = reader.read(bytes.subspan(total));
        if (!count) throw std::runtime_error("Truncated intent");
        total += count;
    }
    if (reader.identity() != before) throw std::runtime_error("Intent changed during read");
    const auto decoded = unprotect_journal(path, data);
    if (decoded.size() > max_journal) throw std::runtime_error("Intent too large");
    return decoded;
}
enum class Location { absent, expected, other };
Location locate(const fs::path& path, const FileIdentity& expected, bool original) {
    auto raw = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return Location::absent;
        return Location::other;
    }
    Handle h(raw);
    try {
        const auto actual = query(h.value, true);
        return actual.same_object(expected) && actual.size == expected.size &&
               actual.modified == expected.modified && (!original || actual.changed == expected.changed)
               ? Location::expected : Location::other;
    } catch (...) { return Location::other; }
}
void rename_no_replace(HANDLE source, const fs::path& destination) {
    const auto name = destination.native();
    const auto bytes = name.size() * sizeof(wchar_t);
    const auto length = sizeof(FILE_RENAME_INFO) + bytes + sizeof(wchar_t);
    std::vector<std::uint64_t> storage((length + sizeof(std::uint64_t) - 1) / sizeof(std::uint64_t));
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = nullptr;
    info->FileNameLength = static_cast<DWORD>(bytes);
    std::memcpy(info->FileName, name.c_str(), bytes + sizeof(wchar_t));
    if (!SetFileInformationByHandle(source, FileRenameInfo, info, static_cast<DWORD>(length)))
        fail_os("No-replace rename");
}

constexpr std::size_t batch_limit = 1024;
constexpr std::size_t batch_journal_limit = 4 * 1024 * 1024;
struct NameLess {
    bool operator()(const fs::path& a, const fs::path& b) const {
        const auto result = CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
        if (!result) fail_os("Compare paths");
        return result == CSTR_LESS_THAN;
    }
};
using Names = std::set<fs::path, NameLess>;
using ObjectKey = std::pair<std::uint64_t, std::array<std::uint8_t, 16>>;
ObjectKey object_key(const FileIdentity& id) { return {id.volume, id.object}; }
void batch_stop(std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
}
fs::path batch_journal(const fs::path& path) {
    auto result = safe_absolute(path);
    if (result.extension() != L".media-batch")
        throw std::runtime_error("Batch journal must use the .media-batch extension");
    return result;
}
bool sha_valid(const std::string& hash) {
    return hash.size() == 64 && std::ranges::all_of(hash, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
void validate_batch(const BatchPlan& plan) {
    if (!plan.valid() || plan.entries.size() > batch_limit)
        throw std::runtime_error("Invalid batch size or preview");
    const auto journal = batch_journal(plan.journal);
    Names sources, targets, stages;
    Names spelling;
    std::set<ObjectKey> objects;
    for (const auto& e : plan.entries) {
        for (const auto* p : {&e.source, &e.destination, &e.staging}) {
            if (safe_absolute(*p) != *p || !path_equal(p->parent_path(), journal.parent_path()) ||
                path_equal(*p, journal))
                throw std::runtime_error("Invalid batch path");
            const auto [it, inserted] = spelling.insert(*p);
            if (!inserted && it->native() != p->native())
                throw std::runtime_error("Conflicting case spellings in batch");
        }
        if (path_equal(e.source, e.destination) ||
            e.source.extension() != e.destination.extension() ||
            e.source.extension() != e.staging.extension() ||
            !sources.insert(e.source).second || !targets.insert(e.destination).second ||
            !stages.insert(e.staging).second || !objects.insert(object_key(e.fingerprint.identity)).second ||
            !sha_valid(e.fingerprint.sha256))
            throw std::runtime_error("Conflicting batch entries");
    }
    for (const auto& stage : stages)
        if (sources.contains(stage) || targets.contains(stage))
            throw std::runtime_error("Staging path overlaps batch names");
}
std::string batch_encode(const BatchPlan& plan) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "MEDIA_BATCH_INTENT\n" << plan.entries.size() << '\n';
    for (const auto& e : plan.entries) {
        const auto& id = e.fingerprint.identity;
        out << hex_name(e.source.filename()) << ' ' << hex_name(e.destination.filename()) << ' '
            << hex_name(e.staging.filename()) << ' ' << id.volume << ' '
            << hex_bytes(id.object.data(), id.object.size()) << ' ' << id.size << ' '
            << id.modified << ' ' << id.changed << ' ' << e.fingerprint.sha256 << '\n';
    }
    const auto body = out.str();
    return body + std::to_string(checksum(body)) + "\n";
}
BatchPlan batch_decode(const fs::path& journal, const std::string& data) {
    if (data.size() < 2 || data.size() > batch_journal_limit || data.back() != '\n')
        throw std::runtime_error("Invalid batch journal length");
    const auto split = data.rfind('\n', data.size() - 2);
    if (split == std::string::npos) throw std::runtime_error("Missing batch checksum");
    const auto body = data.substr(0, split + 1);
    if (data.substr(split + 1) != std::to_string(checksum(body)) + "\n")
        throw std::runtime_error("Batch checksum mismatch");
    std::istringstream in(body);
    in.imbue(std::locale::classic());
    std::string magic;
    std::size_t count{};
    if (!(in >> magic >> count) || magic != "MEDIA_BATCH_INTENT" ||
        count == 0 || count > batch_limit) throw std::runtime_error("Invalid batch header");
    BatchPlan plan;
    plan.journal = journal;
    plan.entries.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        std::string a, b, c, object;
        BatchEntry e;
        auto& id = e.fingerprint.identity;
        if (!(in >> a >> b >> c >> id.volume >> object >> id.size >> id.modified >>
              id.changed >> e.fingerprint.sha256))
            throw std::runtime_error("Incomplete batch entry");
        const auto bytes = unhex(object);
        if (bytes.size() != id.object.size()) throw std::runtime_error("Invalid batch object identifier");
        std::copy(bytes.begin(), bytes.end(), id.object.begin());
        e.source = journal.parent_path() / decode_name(a);
        e.destination = journal.parent_path() / decode_name(b);
        e.staging = journal.parent_path() / decode_name(c);
        plan.entries.push_back(std::move(e));
    }
    validate_batch(plan);
    if (batch_encode(plan) != data) throw std::runtime_error("Noncanonical batch journal");
    return plan;
}
std::string read_batch(HANDLE h, const fs::path& journal,std::string* digest=nullptr) {
    const auto initial = query(h, true);
    if (!initial.size || initial.size > journal_envelope_limit)
        throw std::runtime_error("Invalid batch journal size");
    std::string data(static_cast<std::size_t>(initial.size), '\0');
    DWORD count{};
    if (!ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &count, nullptr))
        fail_os("Read batch intent");
    if (count != data.size() || query(h, true) != initial)
        throw std::runtime_error("Incomplete or changed batch intent");
    if(digest)*digest=sha256_bytes(std::as_writable_bytes(std::span(data)));
    return unprotect_journal(journal, data);
}
Handle open_batch(const fs::path& journal) {
    return opened(CreateFileW(journal.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr), "Open exclusive batch intent");
}
bool request_id_valid(const std::string& id) {
    return id.size()==32 && std::ranges::all_of(id,[](char c){
        return (c>='0'&&c<='9')||(c>='a'&&c<='f');
    });
}
struct RecoveryClaim {
    std::vector<Handle> locks;
    Handle claimed;
    fs::path completion;
    std::string body;
    RecoveryClaim(std::vector<Handle> dirs,Handle file,fs::path marker,std::string content)
        :locks(std::move(dirs)),claimed(std::move(file)),completion(std::move(marker)),body(std::move(content)){}
    void complete() {
        const auto marker=write_intent(completion,"COMPLETED\n"+body);
        static_cast<void>(marker);
    }
};
std::unique_ptr<RecoveryClaim> claim_recovery(const RecoveryRequest* request,
    const fs::path& journal,const std::string& digest,std::string_view goal) {
    if(!request)return {};
    const auto action=goal=="batch-apply"?RecoveryAction::batch_apply:
        goal=="batch-undo"?RecoveryAction::batch_undo:
        goal=="transfer-apply"?RecoveryAction::transfer_apply:
        goal=="transfer-undo"?RecoveryAction::transfer_undo:
        goal=="batch-execute"?RecoveryAction::batch_execute:
        goal=="transfer-copy"?RecoveryAction::transfer_copy:RecoveryAction::transfer_relocate;
    if(request->action!=action)throw std::runtime_error("Recovery action differs from approved action");
    if(!request_id_valid(request->request_id)||!sha_valid(request->expected_journal_sha256)||
       request->expected_journal_sha256!=digest)
        throw std::runtime_error("Invalid or stale recovery request");
    const auto directory=checked_absolute_path(request->receipt_directory);
    auto locks=lock_parents(directory);
    verify_private_workspace(directory);
    if(fs::equivalent(directory,journal.parent_path()))
        throw std::runtime_error("Recovery receipts require a separate trusted directory");
    const auto claim=directory/(request->request_id+".media-claim");
    const auto completion=directory/(request->request_id+".media-complete");
    if(locate(completion,{},false)!=Location::absent)
        throw std::runtime_error("Recovery request already completed or occupied");
    const auto body="MEDIA_RECOVERY_REQUEST\n"+request->request_id+"\n"+
        digest+"\n"+std::string(goal)+"\n"+hex_name(journal)+"\n";
    if(body.size()>max_journal-16)throw std::runtime_error("Recovery receipt too large");
    auto handle=write_intent(claim,body);
    return std::make_unique<RecoveryClaim>(std::move(locks),std::move(handle),completion,body);
}

struct Observation {
    fs::path path;
    FileIdentity identity;
};
std::vector<Observation> observe_batch(const BatchPlan& plan, std::stop_token stop) {
    Names names;
    std::map<ObjectKey, std::size_t> lookup;
    for (std::size_t i = 0; i < plan.entries.size(); ++i) {
        const auto& e = plan.entries[i];
        names.insert(e.source);
        names.insert(e.destination);
        names.insert(e.staging);
        lookup.emplace(object_key(e.fingerprint.identity), i);
    }
    std::vector<Observation> found(plan.entries.size());
    for (const auto& path : names) {
        batch_stop(stop);
        const auto raw = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (raw == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND) continue;
            fail_os("Open batch candidate");
        }
        Handle handle(raw);
        const auto id = query(handle.value, true);
        const auto where = lookup.find(object_key(id));
        if (where == lookup.end()) throw std::runtime_error("Unexpected file occupies batch path");
        const auto index = where->second;
        const auto& expected = plan.entries[index];
        if (!found[index].path.empty() ||
            (!path_equal(path, expected.source) && !path_equal(path, expected.destination) &&
             !path_equal(path, expected.staging)))
            throw std::runtime_error("Unexpected batch file location");
        if (id.size != expected.fingerprint.identity.size ||
            id.modified != expected.fingerprint.identity.modified)
            throw std::runtime_error("Batch file metadata changed");
        const auto actual = fingerprint(path, stop);
        if (actual.identity != id || actual.sha256 != expected.fingerprint.sha256)
            throw std::runtime_error("Batch file content changed");
        found[index] = {path, id};
    }
    for (const auto& item : found)
        if (item.path.empty()) throw std::runtime_error("Batch file missing");
    return found;
}
bool at_goal(const BatchPlan& plan, const std::vector<Observation>& found, BatchGoal goal) {
    for (std::size_t i = 0; i < found.size(); ++i) {
        const auto& e = plan.entries[i];
        if (!path_equal(found[i].path, goal == BatchGoal::apply ? e.destination : e.source))
            return false;
    }
    return true;
}
void batch_move(Observation& from, const fs::path& to, std::stop_token stop) {
    batch_stop(stop);
    auto source = opened(CreateFileW(from.path.c_str(), DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr),
        "Open batch source");
    if (query(source.value, true) != from.identity)
        throw std::runtime_error("Batch source changed since verification");
    if (locate(to, from.identity, false) != Location::absent)
        throw std::runtime_error("Batch target is not absent");
    rename_no_replace(source.value, to);
    const auto after = query(source.value, true);
    if (!after.same_object(from.identity) || after.size != from.identity.size ||
        after.modified != from.identity.modified)
        throw std::runtime_error("Batch identity changed during rename");
    from = {to, after};
}
void drive_batch(const BatchPlan& plan, std::vector<Observation> found, BatchGoal goal,
                 std::stop_token stop, BatchHook hook) {
    if (at_goal(plan, found, goal)) return;
    for (std::size_t i = 0; i < found.size(); ++i) {
        batch_stop(stop);
        if (!path_equal(found[i].path, plan.entries[i].staging)) {
            batch_move(found[i], plan.entries[i].staging, stop);
            if (hook) hook(BatchCheckpoint::staged, i);
        }
    }
    found = observe_batch(plan, stop);
    for (std::size_t i = 0; i < found.size(); ++i) {
        batch_stop(stop);
        const auto& e = plan.entries[i];
        if (!path_equal(found[i].path, e.staging))
            throw std::runtime_error("Batch staging postcondition failed");
        batch_move(found[i], goal == BatchGoal::apply ? e.destination : e.source, stop);
        if (hook) hook(BatchCheckpoint::published, i);
    }
    if (!at_goal(plan, observe_batch(plan, stop), goal))
        throw std::runtime_error("Batch postcondition failed");
}

fs::path decode_absolute(const std::string& text) {
    const auto bytes = unhex(text);
    const auto* begin = reinterpret_cast<const char8_t*>(bytes.data());
    const fs::path path(std::u8string(begin, begin + bytes.size()));
    if (!path.is_absolute() || safe_absolute(path) != path)
        throw std::runtime_error("Invalid transfer path");
    return path;
}
void validate_transfer(const TransferPlan& plan) {
    if (plan.kind != TransferKind::copy && plan.kind != TransferKind::relocate)
        throw std::runtime_error("Unknown transfer kind");
    Names paths;
    for (const auto* p : {&plan.source, &plan.destination, &plan.staging, &plan.journal}) {
        if (safe_absolute(*p) != *p || !paths.insert(*p).second)
            throw std::runtime_error("Invalid or overlapping transfer paths");
    }
    if (!path_equal(plan.destination.parent_path(), plan.journal.parent_path()) ||
        !path_equal(plan.staging.parent_path(), plan.journal.parent_path()) ||
        plan.journal.extension() != L".media-transfer" ||
        plan.staging.extension() != L".media-partial" ||
        plan.source.extension() != plan.destination.extension() ||
        !sha_valid(plan.fingerprint.sha256))
        throw std::runtime_error("Invalid transfer plan");
}
std::string transfer_encode(const TransferPlan& plan) {
    const auto& id = plan.fingerprint.identity;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "MEDIA_TRANSFER_INTENT\n" << (plan.kind == TransferKind::copy ? "copy" : "relocate") << '\n'
        << hex_name(plan.source) << '\n' << hex_name(plan.destination.filename()) << '\n'
        << hex_name(plan.staging.filename()) << '\n' << id.volume << '\n'
        << hex_bytes(id.object.data(), id.object.size()) << '\n' << id.size << '\n'
        << id.modified << '\n' << id.changed << '\n' << plan.fingerprint.sha256 << '\n';
    const auto body = out.str();
    return body + std::to_string(checksum(body)) + "\n";
}
TransferPlan transfer_decode(const fs::path& journal, const std::string& data) {
    std::istringstream in(data);
    in.imbue(std::locale::classic());
    std::string magic, kind, source, destination, staging, object;
    TransferPlan plan{};
    auto& id = plan.fingerprint.identity;
    if (!(in >> magic >> kind >> source >> destination >> staging >> id.volume >> object >>
          id.size >> id.modified >> id.changed >> plan.fingerprint.sha256) ||
        magic != "MEDIA_TRANSFER_INTENT" || (kind != "copy" && kind != "relocate"))
        throw std::runtime_error("Invalid transfer intent");
    plan.kind = kind == "copy" ? TransferKind::copy : TransferKind::relocate;
    plan.source = decode_absolute(source);
    plan.destination = journal.parent_path() / decode_name(destination);
    plan.staging = journal.parent_path() / decode_name(staging);
    plan.journal = journal;
    const auto bytes = unhex(object);
    if (bytes.size() != id.object.size()) throw std::runtime_error("Invalid transfer identifier");
    std::copy(bytes.begin(), bytes.end(), id.object.begin());
    validate_transfer(plan);
    if (transfer_encode(plan) != data) throw std::runtime_error("Invalid transfer checksum or fields");
    return plan;
}
void absent_transfer_targets(const TransferPlan& plan) {
    for (const auto* p : {&plan.destination, &plan.staging, &plan.journal})
        if (locate(*p, {}, false) != Location::absent)
            throw std::runtime_error("Transfer target or journal already exists");
}
void require_plain_copy_source(HANDLE handle, const fs::path& path) {
    FILE_BASIC_INFO basic{};
    if (!GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)))
        fail_os("Query copy attributes");
    constexpr DWORD unsupported = FILE_ATTRIBUTE_ENCRYPTED | FILE_ATTRIBUTE_SPARSE_FILE |
        FILE_ATTRIBUTE_COMPRESSED | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_SYSTEM |
        FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_REPARSE_POINT;
    if (basic.FileAttributes & unsupported)
        throw std::runtime_error("Special file attributes require an archival copy implementation");
    WIN32_FIND_STREAM_DATA stream{};
    const auto search = FindFirstStreamW(path.c_str(), FindStreamInfoStandard, &stream, 0);
    if (search == INVALID_HANDLE_VALUE) fail_os("Enumerate source streams");
    const bool ordinary = std::wstring_view(stream.cStreamName) == L"::$DATA";
    const auto next = FindNextStreamW(search, &stream);
    const auto error = GetLastError();
    FindClose(search);
    if (!ordinary || next || error != ERROR_HANDLE_EOF)
        throw std::runtime_error("Named streams or stream enumeration errors are unsupported");
}
void rewind_handle(HANDLE h) {
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(h, zero, nullptr, FILE_BEGIN)) fail_os("Rewind transfer file");
}
DWORD read_block(HANDLE h, std::vector<std::byte>& buffer) {
    DWORD count{};
    if (!ReadFile(h, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
        fail_os("Read transfer file");
    return count;
}
struct CopySecurity {
    PSECURITY_DESCRIPTOR descriptor{};
    PSID owner{}, group{};
    PACL dacl{};
    SECURITY_DESCRIPTOR_CONTROL control{};
    CopySecurity(HANDLE handle) {
        const auto status=GetSecurityInfo(handle,SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
            &owner,&group,&dacl,nullptr,&descriptor);
        if(status!=ERROR_SUCCESS) {
            if(descriptor)LocalFree(descriptor);
            SetLastError(status);
            fail_os("Inspect copy security");
        }
        DWORD revision{};
        if(!owner||!group||!dacl||!GetSecurityDescriptorControl(descriptor,&control,&revision)){
            LocalFree(descriptor);
            throw std::runtime_error("Unsupported copy security descriptor");
        }
    }
    ~CopySecurity(){if(descriptor)LocalFree(descriptor);}
    CopySecurity(const CopySecurity&)=delete;
    CopySecurity& operator=(const CopySecurity&)=delete;
};
void require_matching_copy_security(HANDLE source,HANDLE target) {
    const CopySecurity a(source),b(target);
    if(!EqualSid(a.owner,b.owner)||!EqualSid(a.group,b.group)||
       ((a.control^b.control)&SE_DACL_PROTECTED)||a.dacl->AclRevision!=b.dacl->AclRevision||
       a.dacl->AceCount!=b.dacl->AceCount)
        throw std::runtime_error("Copy would change owner, group or access control");
    for(DWORD i=0;i<a.dacl->AceCount;++i){
        void* left{};void* right{};
        if(!GetAce(a.dacl,i,&left)||!GetAce(b.dacl,i,&right))fail_os("Inspect copy access entry");
        const auto* first=static_cast<const ACE_HEADER*>(left);
        const auto* second=static_cast<const ACE_HEADER*>(right);
        if(first->AceSize!=second->AceSize||std::memcmp(left,right,first->AceSize)!=0)
            throw std::runtime_error("Copy would change access control");
    }
}
void verified_copy(const TransferPlan& plan, HANDLE source, std::stop_token stop, TransferHook hook) {
    require_plain_copy_source(source, plan.source);
    require_storage_capacity(discover_storage(plan.staging.parent_path()), plan.fingerprint.identity.size);
    auto buffer_reservation = shared_buffer_budget().acquire(2 * file_read_block_bytes, stop);
    FILE_BASIC_INFO source_basic{};
    if (!GetFileInformationByHandleEx(source,FileBasicInfo,&source_basic,sizeof(source_basic)))
        fail_os("Read source metadata");
    constexpr DWORD supported_attributes = FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE |
        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;
    if(source_basic.FileAttributes & ~supported_attributes)
        throw std::runtime_error("Unsupported source attributes");
    auto target = opened(CreateFileW(plan.staging.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
        0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr),
        "Create exclusive staging file");
    require_matching_copy_security(source,target.value);
    std::vector<std::byte> left(file_read_block_bytes), right(file_read_block_bytes);
    std::uint64_t total{};
    for (;;) {
        batch_stop(stop);
        const auto n = read_block(source, left);
        if (!n) break;
        if (n > plan.fingerprint.identity.size - total)
            throw std::runtime_error("Copy source grew during transfer");
        DWORD written{};
        auto requested=n;
#ifdef MEDIA_ENABLE_FAULT_FIXTURES
        using testing::IoFault;
        using testing::ScopedIoFault;
        if(ScopedIoFault::hit(IoFault::write_error))ScopedIoFault::fail_io();
        if(ScopedIoFault::hit(IoFault::short_write))
            requested=static_cast<DWORD>(std::min<std::size_t>(n,ScopedIoFault::short_count()));
#endif
        if (!WriteFile(target.value, left.data(), requested, &written, nullptr)) fail_os("Write staging file");
        if (written != n) throw std::runtime_error("Short staging write");
        total += n;
        if (hook) hook(TransferCheckpoint::block_written, total);
    }
    if (total != plan.fingerprint.identity.size) throw std::runtime_error("Copy size mismatch");
    if (!FlushFileBuffers(target.value)) fail_os("Flush staging data");
    rewind_handle(source);
    rewind_handle(target.value);
    total = 0;
    for (;;) {
        batch_stop(stop);
        const auto n = read_block(source, left);
        const auto m = read_block(target.value, right);
        if (n != m || std::memcmp(left.data(), right.data(), n) != 0)
            throw std::runtime_error("Staging byte verification failed");
        if (!n) break;
        total += n;
    }
    if (total != plan.fingerprint.identity.size || query(source, true) != plan.fingerprint.identity ||
        query(target.value, true).size != total)
        throw std::runtime_error("Copy identity or size changed");
    FILE_BASIC_INFO desired=source_basic;
    desired.ChangeTime.QuadPart=0;
    if(!SetFileInformationByHandle(target.value,FileBasicInfo,&desired,sizeof(desired)))
        fail_os("Set copy metadata");
    FILE_BASIC_INFO observed{};
    if(!GetFileInformationByHandleEx(target.value,FileBasicInfo,&observed,sizeof(observed)))
        fail_os("Verify copy metadata");
    if(observed.CreationTime.QuadPart!=source_basic.CreationTime.QuadPart||
       observed.LastWriteTime.QuadPart!=source_basic.LastWriteTime.QuadPart||
       observed.LastAccessTime.QuadPart!=source_basic.LastAccessTime.QuadPart||
       observed.FileAttributes!=source_basic.FileAttributes)
        throw std::runtime_error("Copy metadata verification failed");
    require_matching_copy_security(source,target.value);
    if (!FlushFileBuffers(target.value)) fail_os("Flush staging metadata");
    if (hook) hook(TransferCheckpoint::staging_verified, total);
    batch_stop(stop);
    rename_no_replace(target.value, plan.destination);
    if (hook) hook(TransferCheckpoint::published, total);
}
bool matches_copy(const fs::path& path, const TransferPlan& plan) {
    FileReader source(plan.source),target(path);
    const auto actual = fingerprint(path);
    return source.identity()==plan.fingerprint.identity &&
        target.identity()==actual.identity &&
        actual.identity.size == plan.fingerprint.identity.size &&
        !actual.identity.same_object(plan.fingerprint.identity) &&
        actual.sha256 == plan.fingerprint.sha256 &&
        source.metadata()==target.metadata();
}

}
#endif

#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void execute_journaled_rename(const RenameEntry& input, const fs::path& journal_path,
                             RenameHook hook) {
#ifdef _WIN32
    const NativeMutationGuard mutation;
    const RenameEntry entry{safe_absolute(input.source), safe_absolute(input.destination), input.identity};
    const auto journal = safe_absolute(journal_path);
    if (!path_equal(entry.source.parent_path(), entry.destination.parent_path()) ||
        !path_equal(entry.source.parent_path(), journal.parent_path()) ||
        entry.source.extension() != entry.destination.extension() ||
        journal.extension() != L".media-intent" ||
        path_equal(entry.source, entry.destination) ||
        path_equal(entry.source, journal) || path_equal(entry.destination, journal))
        throw std::runtime_error("Unsupported rename or journal location");
    const auto locks = lock_parents(entry.source.parent_path());
    static_cast<void>(locks);
    auto source = opened(CreateFileW(entry.source.c_str(), DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr),
        "Open source for exclusive rename");
    if (query(source.value, true) != entry.identity)
        throw std::runtime_error("Source changed since preview");
    if (locate(entry.destination, entry.identity, false) != Location::absent)
        throw std::runtime_error("Destination is not absent");
    const auto intent = write_intent(journal, encode(entry));
    static_cast<void>(intent);
    if (hook) hook(RenameCheckpoint::intent_flushed);
    rename_no_replace(source.value, entry.destination);
    if (hook) hook(RenameCheckpoint::file_renamed);
#else
    static_cast<void>(input);
    static_cast<void>(journal_path);
    static_cast<void>(hook);
    throw std::runtime_error("Journaled rename is only supported on Windows NTFS");
#endif
}

#endif
RenameState inspect_rename_journal(const fs::path& journal_path) {
#ifdef _WIN32
    try {
        const auto journal = safe_absolute(journal_path);
        if (journal.extension() != L".media-intent") return RenameState::invalid_journal;
        const auto locks = lock_parents(journal.parent_path());
        static_cast<void>(locks);
        const auto entry = decode(journal, read_intent(journal));
        const auto source = locate(entry.source, entry.identity, true);
        const auto destination = locate(entry.destination, entry.identity, false);
        if (source == Location::expected && destination == Location::absent) return RenameState::not_applied;
        if (source == Location::absent && destination == Location::expected) return RenameState::applied;
        return RenameState::conflict;
    } catch (...) { return RenameState::invalid_journal; }
#else
    static_cast<void>(journal_path);
    return RenameState::invalid_journal;
#endif
}

BatchPlan plan_batch_rename(const std::vector<RenameRequest>& requests,
                            const fs::path& journal_path, std::stop_token stop) {
    BatchPlan plan;
#ifdef _WIN32
    try {
        plan.journal = batch_journal(journal_path);
        if (requests.empty() || requests.size() > batch_limit)
            throw std::runtime_error("Batch requires 1 to 1024 files");
        const auto locks = lock_parents(plan.journal.parent_path());
        static_cast<void>(locks);
        if (locate(plan.journal, {}, false) != Location::absent)
            throw std::runtime_error("Batch journal already exists");
        for (std::size_t i = 0; i < requests.size(); ++i) {
            batch_stop(stop);
            const auto& request = requests[i];
            if (!valid_windows_filename(request.filename)) throw std::runtime_error("Invalid target filename");
            const auto source = safe_absolute(request.source);
            const auto destination = source.parent_path() / request.filename;
            const auto staging = source.parent_path() /
                (plan.journal.stem().native() + L".stage-" + std::to_wstring(i) + source.extension().native());
            plan.entries.push_back({source, destination, staging, fingerprint(source, stop)});
        }
        validate_batch(plan);
        const auto found = observe_batch(plan, stop);
        if (!at_goal(plan, found, BatchGoal::undo))
            throw std::runtime_error("Batch preview is not in its original state");
        for (std::size_t i = 0; i < found.size(); ++i)
            if (found[i].identity != plan.entries[i].fingerprint.identity)
                throw std::runtime_error("Batch file changed since preview");
    } catch (const std::exception& error) {
        plan.entries.clear();
        plan.issues.push_back({journal_path, error.what()});
    }
#else
    static_cast<void>(requests);
    static_cast<void>(stop);
    plan.issues.push_back({journal_path, "Batch rename requires Windows NTFS"});
#endif
    return plan;
}

static void execute_batch_impl(const BatchPlan& plan, std::stop_token stop, BatchHook hook,const RecoveryRequest* request) {
#ifdef _WIN32
    const NativeMutationGuard mutation;
    validate_batch(plan);
    const auto journal = batch_journal(plan.journal);
    const auto locks = lock_parents(journal.parent_path());
    static_cast<void>(locks);
    const auto found = observe_batch(plan, stop);
    if (!at_goal(plan, found, BatchGoal::undo))
        throw std::runtime_error("Batch is not in original state");
    for (std::size_t i = 0; i < found.size(); ++i)
        if (found[i].identity != plan.entries[i].fingerprint.identity)
            throw std::runtime_error("Batch file changed since preview");
    batch_stop(stop);
    auto encoded = batch_encode(plan);
    if (encoded.size() > batch_journal_limit) throw std::runtime_error("Batch journal too large");
    const auto claim=claim_recovery(request,journal,request?sha256_bytes(std::as_writable_bytes(std::span(encoded))):std::string{},"batch-execute");
    const auto intent = write_intent(journal, encoded);
    static_cast<void>(intent);
    if (hook) hook(BatchCheckpoint::intent_flushed, 0);
    drive_batch(plan, found, BatchGoal::apply, stop, hook);
    if(claim)claim->complete();
#else
    static_cast<void>(request);
    static_cast<void>(plan);
    static_cast<void>(stop);
    static_cast<void>(hook);
    throw std::runtime_error("Batch rename requires Windows NTFS");
#endif
}

BatchState inspect_batch_rename(const fs::path& input) {
#ifdef _WIN32
    try {
        const auto journal = batch_journal(input);
        const auto locks = lock_parents(journal.parent_path());
        static_cast<void>(locks);
        const auto intent = open_batch(journal);
        const auto plan = batch_decode(journal, read_batch(intent.value, journal));
        try {
            const auto found = observe_batch(plan, {});
            if (at_goal(plan, found, BatchGoal::undo)) return BatchState::original;
            if (at_goal(plan, found, BatchGoal::apply)) return BatchState::applied;
            return BatchState::staged_or_partial;
        } catch (...) { return BatchState::conflict; }
    } catch (...) { return BatchState::invalid_journal; }
#else
    static_cast<void>(input);
    return BatchState::invalid_journal;
#endif
}

static void recover_batch_impl(const fs::path& input, BatchGoal goal,
                          std::stop_token stop, BatchHook hook,const RecoveryRequest* request) {
#ifdef _WIN32
    const NativeMutationGuard mutation;
    const auto journal = batch_journal(input);
    const auto locks = lock_parents(journal.parent_path());
    static_cast<void>(locks);
    const auto intent = open_batch(journal);
    std::string digest;
    const auto plan = batch_decode(journal, read_batch(intent.value, journal,request?&digest:nullptr));
    if (goal != BatchGoal::apply && goal != BatchGoal::undo)
        throw std::runtime_error("Unknown batch goal");
    batch_stop(stop);
    const auto claim=claim_recovery(request,journal,digest,goal==BatchGoal::apply?"batch-apply":"batch-undo");
    drive_batch(plan, observe_batch(plan, stop), goal, stop, hook);
    if(claim)claim->complete();
#else
    static_cast<void>(request);
    static_cast<void>(input);
    static_cast<void>(goal);
    static_cast<void>(stop);
    static_cast<void>(hook);
    throw std::runtime_error("Batch rename requires Windows NTFS");
#endif
}

TransferPlan plan_transfer(TransferKind kind, const fs::path& source,
                           const fs::path& destination, const fs::path& journal,
                           std::stop_token stop) {
#ifdef _WIN32
    TransferPlan plan{kind, safe_absolute(source), safe_absolute(destination), {},
                      safe_absolute(journal), {}};
    plan.staging = plan.journal.parent_path() /
        (plan.journal.stem().native() + L".media-partial");
    const auto source_locks = lock_parents(plan.source.parent_path());
    const auto destination_locks = lock_parents(plan.destination.parent_path());
    static_cast<void>(source_locks);
    static_cast<void>(destination_locks);
    plan.fingerprint = fingerprint(plan.source, stop);
    validate_transfer(plan);
    absent_transfer_targets(plan);
    if (kind == TransferKind::copy) {
        auto h = opened(CreateFileW(plan.source.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr), "Open copy source");
        if (query(h.value, true) != plan.fingerprint.identity)
            throw std::runtime_error("Source changed during preview");
        require_plain_copy_source(h.value, plan.source);
    }
    return plan;
#else
    static_cast<void>(kind); static_cast<void>(source); static_cast<void>(destination);
    static_cast<void>(journal); static_cast<void>(stop);
    throw std::runtime_error("Transfer requires Windows NTFS");
#endif
}
static void execute_transfer_impl(const TransferPlan& plan, std::stop_token stop, TransferHook hook,const RecoveryRequest* request) {
#ifdef _WIN32
    const NativeMutationGuard mutation;
    validate_transfer(plan);
    const auto source_locks = lock_parents(plan.source.parent_path());
    const auto destination_locks = lock_parents(plan.destination.parent_path());
    static_cast<void>(source_locks);
    static_cast<void>(destination_locks);
    absent_transfer_targets(plan);
    batch_stop(stop);
    // Bind the operation handle to the identity observed during hashing.
    const auto actual = fingerprint(plan.source, stop);
    if (actual.identity != plan.fingerprint.identity || actual.sha256 != plan.fingerprint.sha256)
        throw std::runtime_error("Transfer source changed since preview");
    const DWORD access = plan.kind == TransferKind::copy ? GENERIC_READ : DELETE | FILE_READ_ATTRIBUTES;
    auto source = opened(CreateFileW(plan.source.c_str(), access, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr), "Open transfer source");
    if (query(source.value, true) != actual.identity)
        throw std::runtime_error("Transfer source identity changed");
    if (plan.kind == TransferKind::relocate) {
        FILE_ID_INFO target_volume{};
        if (!GetFileInformationByHandleEx(destination_locks.back().value, FileIdInfo,
                                          &target_volume, sizeof(target_volume)))
            fail_os("Query target volume");
        if (target_volume.VolumeSerialNumber != actual.identity.volume)
            throw std::runtime_error("Cross-volume relocation is not supported");
    } else {
        require_plain_copy_source(source.value, plan.source);
    }
    auto data = transfer_encode(plan);
    if (data.size() > max_journal) throw std::runtime_error("Transfer intent too large");
    if(request&&fs::equivalent(checked_absolute_path(request->receipt_directory),plan.source.parent_path()))
        throw std::runtime_error("Approval receipt directory overlaps source directory");
    const auto claim=claim_recovery(request,plan.journal,
        request?sha256_bytes(std::as_writable_bytes(std::span(data))):std::string{},
        plan.kind==TransferKind::copy?"transfer-copy":"transfer-relocate");
    const auto intent = write_intent(plan.journal, data);
    static_cast<void>(intent);
    if (hook) hook(TransferCheckpoint::intent_flushed, 0);
    batch_stop(stop);
    if (plan.kind == TransferKind::copy) verified_copy(plan, source.value, stop, hook);
    else {
        rename_no_replace(source.value, plan.destination);
        if (hook) hook(TransferCheckpoint::published, actual.identity.size);
    }
    if(claim)claim->complete();
#else
    static_cast<void>(request);
    static_cast<void>(plan); static_cast<void>(stop); static_cast<void>(hook);
    throw std::runtime_error("Transfer requires Windows NTFS");
#endif
}
TransferState inspect_transfer(const fs::path& input) {
#ifdef _WIN32
    try {
        const auto journal = safe_absolute(input);
        const auto destination_locks = lock_parents(journal.parent_path());
        static_cast<void>(destination_locks);
        const auto intent = open_batch(journal);
        const auto data = read_batch(intent.value, journal);
        if (data.size() > max_journal) return TransferState::invalid_journal;
        const auto plan = transfer_decode(journal, data);
        try {
            const auto source_locks = lock_parents(plan.source.parent_path());
            static_cast<void>(source_locks);
            const auto original = locate(plan.source, plan.fingerprint.identity,
                                         plan.kind == TransferKind::copy);
            const auto dest = locate(plan.destination, plan.fingerprint.identity, false);
            const auto stage = locate(plan.staging, {}, false);
            if (plan.kind == TransferKind::relocate && original == Location::absent &&
                dest == Location::expected && stage == Location::absent &&
                fingerprint(plan.destination).sha256 == plan.fingerprint.sha256)
                return TransferState::relocated;
            if (original != Location::expected ||
                fingerprint(plan.source).sha256 != plan.fingerprint.sha256)
                return TransferState::conflict;
            if (dest == Location::absent && stage == Location::absent) return TransferState::original;
            if (plan.kind == TransferKind::copy && dest == Location::absent &&
                stage != Location::absent) return TransferState::staging_present;
            if (plan.kind == TransferKind::copy && stage == Location::absent &&
                dest != Location::absent && matches_copy(plan.destination, plan))
                return TransferState::matching_copy;
            return TransferState::conflict;
        } catch (...) { return TransferState::conflict; }
    } catch (...) { return TransferState::invalid_journal; }
#else
    static_cast<void>(input);
    return TransferState::invalid_journal;
#endif
}

static void recover_transfer_impl(const fs::path& input, TransferGoal goal,
                      std::stop_token stop, TransferHook hook,const RecoveryRequest* request) {
#ifdef _WIN32
    const NativeMutationGuard mutation;
    if (goal != TransferGoal::apply && goal != TransferGoal::undo)
        throw std::runtime_error("Unknown transfer goal");
    batch_stop(stop);
    const auto journal = safe_absolute(input);
    const auto destination_locks = lock_parents(journal.parent_path());
    const auto intent = open_batch(journal);
    std::string digest;
    const auto data = read_batch(intent.value, journal,request?&digest:nullptr);
    if (data.size() > max_journal) throw std::runtime_error("Transfer intent too large");
    const auto plan = transfer_decode(journal, data);
    const auto source_locks = lock_parents(plan.source.parent_path());
    if(request && fs::equivalent(checked_absolute_path(request->receipt_directory),plan.source.parent_path()))
        throw std::runtime_error("Recovery receipt directory overlaps source directory");
    const auto claim=claim_recovery(request,journal,digest,goal==TransferGoal::apply?"transfer-apply":"transfer-undo");
    static_cast<void>(destination_locks);
    static_cast<void>(source_locks);
    const auto& expected = plan.fingerprint.identity;
    const auto original = locate(plan.source, expected, plan.kind == TransferKind::copy);
    const auto target = locate(plan.destination, expected, false);
    if (locate(plan.staging, {}, false) != Location::absent)
        throw std::runtime_error("Staging occupant requires manual review");
    if (plan.kind == TransferKind::copy) {
        if (goal != TransferGoal::apply || original != Location::expected ||
            target != Location::absent)
            throw std::runtime_error("Copy replay requires an unchanged source and absent targets");
        const auto actual = fingerprint(plan.source, stop);
        if (actual.identity != expected || actual.sha256 != plan.fingerprint.sha256)
            throw std::runtime_error("Copy source changed");
        auto source = opened(CreateFileW(plan.source.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr), "Open recovery source");
        if (query(source.value, true) != actual.identity)
            throw std::runtime_error("Copy source changed during recovery");
        verified_copy(plan, source.value, stop, hook);
        if(claim)claim->complete();
        return;
    }
    const bool at_source = original == Location::expected && target == Location::absent;
    const bool at_target = original == Location::absent && target == Location::expected;
    if (!at_source && !at_target) throw std::runtime_error("Relocation conflict");
    const auto& from = at_source ? plan.source : plan.destination;
    const auto& to = at_source ? plan.destination : plan.source;
    const auto actual = fingerprint(from, stop);
    if (!actual.identity.same_object(expected) || actual.identity.size != expected.size ||
        actual.identity.modified != expected.modified || actual.sha256 != plan.fingerprint.sha256)
        throw std::runtime_error("Relocated file changed");
    if ((at_source && goal == TransferGoal::undo) || (at_target && goal == TransferGoal::apply)) {
        if(claim)claim->complete();
        return;
    }
    auto source = opened(CreateFileW(from.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr), "Open relocation recovery source");
    if (query(source.value, true) != actual.identity)
        throw std::runtime_error("Relocation source changed during recovery");
    FILE_ID_INFO volume{};
    const auto parent = at_source ? destination_locks.back().value : source_locks.back().value;
    if (!GetFileInformationByHandleEx(parent, FileIdInfo, &volume, sizeof(volume)))
        fail_os("Query recovery volume");
    if (volume.VolumeSerialNumber != actual.identity.volume)
        throw std::runtime_error("Cross-volume recovery is not supported");
    if (locate(to, expected, false) != Location::absent)
        throw std::runtime_error("Recovery destination occupied");
    batch_stop(stop);
    rename_no_replace(source.value, to);
    const auto after = query(source.value, true);
    if (!after.same_object(expected) || after.size != expected.size || after.modified != expected.modified)
        throw std::runtime_error("Recovery postcondition failed");
    if (hook) hook(TransferCheckpoint::published, after.size);
    if(claim)claim->complete();
#else
    static_cast<void>(request);
    static_cast<void>(input); static_cast<void>(goal); static_cast<void>(stop); static_cast<void>(hook);
    throw std::runtime_error("Transfer recovery requires Windows NTFS");
#endif
}

TransferPlan plan_quarantine(const fs::path& source, const fs::path& directory,
                              const fs::path& filename, const fs::path& journal,
                              std::stop_token stop) {
    if (!valid_windows_filename(filename))
        throw std::runtime_error("Invalid quarantine filename");
    const auto target = checked_absolute_path(directory);
    require_real_directory_chain(target);
    if (fs::equivalent(checked_absolute_path(source).parent_path(), target))
        throw std::runtime_error("Quarantine must use a separate directory");
    return plan_transfer(TransferKind::relocate, source, target / filename, journal, stop);
}


std::string transfer_plan_digest(const TransferPlan& plan){
#ifdef _WIN32
    validate_transfer(plan);
    auto data=transfer_encode(plan);
    return sha256_bytes(std::as_writable_bytes(std::span(data)));
#else
    static_cast<void>(plan);throw std::runtime_error("Transfer approval requires Windows");
#endif
}
std::string batch_rename_plan_digest(const BatchPlan& plan){
#ifdef _WIN32
    validate_batch(plan);
    auto data=batch_encode(plan);
    return sha256_bytes(std::as_writable_bytes(std::span(data)));
#else
    static_cast<void>(plan);throw std::runtime_error("Batch approval requires Windows");
#endif
}
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void execute_transfer(const TransferPlan& plan,std::stop_token stop,TransferHook hook){
    execute_transfer_impl(plan,stop,hook,nullptr);
}
void execute_batch_rename(const BatchPlan& plan,std::stop_token stop,BatchHook hook){
    execute_batch_impl(plan,stop,hook,nullptr);
}
void recover_batch_rename(const fs::path& input,BatchGoal goal,std::stop_token stop,BatchHook hook,const RecoveryRequest* request){
    recover_batch_impl(input,goal,stop,hook,request);
}
void recover_transfer(const fs::path& input,TransferGoal goal,std::stop_token stop,TransferHook hook,const RecoveryRequest* request){
    recover_transfer_impl(input,goal,stop,hook,request);
}
#endif
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void recover_approved_batch_rename(const fs::path& journal,BatchGoal goal,const RecoveryRequest& request,std::stop_token stop,BatchHook hook){
    recover_batch_impl(journal,goal,stop,hook,&request);
}
void recover_approved_transfer(const fs::path& journal,TransferGoal goal,const RecoveryRequest& request,std::stop_token stop,TransferHook hook){
    recover_transfer_impl(journal,goal,stop,hook,&request);
}
void execute_approved_transfer(const TransferPlan& plan,const MutationApproval& approval,std::stop_token stop,TransferHook hook){
    const RecoveryRequest request{approval.receipt_directory,approval.request_id,approval.expected_plan_sha256,approval.action};
    execute_transfer_impl(plan,stop,hook,&request);
}
void execute_approved_batch_rename(const BatchPlan& plan,const MutationApproval& approval,std::stop_token stop,BatchHook hook){
    const RecoveryRequest request{approval.receipt_directory,approval.request_id,approval.expected_plan_sha256,approval.action};
    execute_batch_impl(plan,stop,hook,&request);
}
#endif
OperationEvidence inspect_operation_evidence(const fs::path& input,const std::string& id) {
#ifdef _WIN32
    try {
        if(!request_id_valid(id))return {};
        const auto directory=checked_absolute_path(input);
        const auto locks=lock_parents(directory);
        verify_private_workspace(directory);
        const auto claim=directory/(id+".media-claim");
        const auto completion=directory/(id+".media-complete");
        if(locate(claim,{},false)==Location::absent){
            OperationEvidence result;
            result.state=locate(completion,{},false)==Location::absent?
                RecoveryReceiptState::missing:RecoveryReceiptState::invalid;
            return result;
        }
        const auto body=read_intent(claim);
        std::istringstream in(body);
        std::string magic,record_id,digest,goal,path,extra;
        if(!(in>>magic>>record_id>>digest>>goal>>path)||in>>extra||
            magic!="MEDIA_RECOVERY_REQUEST"||record_id!=id||!sha_valid(digest)||
            (goal!="batch-apply"&&goal!="batch-undo"&&goal!="transfer-apply"&&goal!="transfer-undo"&&
             goal!="batch-execute"&&goal!="transfer-copy"&&goal!="transfer-relocate"))
            return {};
        const auto journal=decode_absolute(path);
        if(body!="MEDIA_RECOVERY_REQUEST\n"+id+"\n"+digest+"\n"+goal+"\n"+hex_name(journal)+"\n")
            return {};
        auto state=RecoveryReceiptState::claimed;
        if(locate(completion,{},false)!=Location::absent){
            if(read_intent(completion)!="COMPLETED\n"+body)return {};
            state=RecoveryReceiptState::completed;
        }
        return {state,id,std::move(digest),std::move(goal),journal};
    }catch(...){return {};}
#else
    static_cast<void>(input);static_cast<void>(id);
    return {};
#endif
}
RecoveryReceiptState inspect_recovery_receipt(const fs::path& input,const std::string& id){
    return inspect_operation_evidence(input,id).state;
}

#ifdef _WIN32
namespace {
constexpr std::uint64_t evidence_limit=4096;
fs::path evidence_path(const fs::path& directory,std::uint64_t sequence){
    return directory/("history-"+std::to_string(sequence)+".media-evidence");
}
std::string completed_record(const fs::path& directory,std::uint64_t sequence,
    const std::string& previous,const std::string& id){
    if(!request_id_valid(id)||inspect_operation_evidence(directory,id).state!=RecoveryReceiptState::completed)
        throw std::runtime_error("Evidence requires a valid completed receipt");
    const auto claim=fingerprint(directory/(id+".media-claim")).sha256;
    const auto completion=fingerprint(directory/(id+".media-complete")).sha256;
    return "MEDIA_EVIDENCE_CHAIN\n"+std::to_string(sequence)+"\n"+previous+"\n"+
        id+"\n"+claim+"\n"+completion+"\n";
}
std::set<std::string> verify_chain_locked(const fs::path& directory,const EvidenceAnchor& expected,bool allow_one_tail=false){
    if(expected.count>evidence_limit||!sha_valid(expected.tip)||
       (!expected.count&&expected.tip!=std::string(64,'0')))
        throw std::invalid_argument("Invalid external evidence anchor");
    std::string previous(64,'0');
    std::set<std::string> seen;
    for(std::uint64_t i=1;i<=expected.count;++i){
        auto body=read_intent(evidence_path(directory,i));
        std::istringstream stream(body);
        std::string magic,sequence,parent,id,claim,completion,extra;
        if(!(stream>>magic>>sequence>>parent>>id>>claim>>completion)||stream>>extra||
            magic!="MEDIA_EVIDENCE_CHAIN"||sequence!=std::to_string(i)||parent!=previous||
            !seen.insert(id).second||body!=completed_record(directory,i,previous,id))
            throw std::runtime_error("Invalid or altered evidence chain record");
        previous=sha256_bytes(std::as_writable_bytes(std::span(body)));
    }
    if(previous!=expected.tip)throw std::runtime_error("External evidence anchor mismatch");
    // Reject unacknowledged records; recovery requires the caller to review
    // the ambiguous append rather than silently replacing its trusted anchor.
    std::uint64_t entries{};
    for(const auto& entry:fs::directory_iterator(directory)){
        if(entry.path().extension()!=".media-evidence")continue;
        const auto name=entry.path().stem().string();
        if(!name.starts_with("history-"))throw std::runtime_error("Unexpected evidence record");
        const auto suffix=std::string_view(name).substr(8);
        std::uint64_t seq{};
        const auto parsed=std::from_chars(suffix.data(),suffix.data()+suffix.size(),seq);
        if(parsed.ec!=std::errc{}||parsed.ptr!=suffix.data()+suffix.size()||
           !seq||seq>expected.count+static_cast<unsigned>(allow_one_tail)||suffix!=std::to_string(seq))
            throw std::runtime_error("Unacknowledged or invalid evidence record");
        if(++entries>expected.count+static_cast<unsigned>(allow_one_tail))throw std::runtime_error("Unexpected evidence record count");
    }
    if(entries!=expected.count+static_cast<unsigned>(allow_one_tail))throw std::runtime_error("Evidence history is incomplete");
    return seen;
}
std::vector<OperationEvidence> pending_locked(const fs::path& directory,const std::set<std::string>& enrolled){
    std::set<std::string> ids;
    std::size_t entries{};
    for(const auto& entry:fs::directory_iterator(directory)){
        if(++entries>32768)throw std::runtime_error("Evidence directory scan limit exceeded");
        const auto suffix=entry.path().extension();
        if(suffix!=".media-claim"&&suffix!=".media-complete")continue;
        const auto id=entry.path().stem().string();
        if(!request_id_valid(id))throw std::runtime_error("Invalid receipt filename");
        ids.insert(id);
    }
    std::vector<OperationEvidence> result;
    for(const auto& id:ids){
        const auto evidence=inspect_operation_evidence(directory,id);
        if(evidence.state==RecoveryReceiptState::invalid||evidence.state==RecoveryReceiptState::missing)
            throw std::runtime_error("Invalid or orphaned operation receipt");
        if(!enrolled.contains(id)&&evidence.state==RecoveryReceiptState::completed)
            result.push_back(evidence);
    }
    return result;
}
}
#endif
void verify_operation_chain(const fs::path& input,const EvidenceAnchor& expected){
#ifdef _WIN32
    const NativeMutationGuard guard;
    const auto directory=checked_absolute_path(input);
    const auto locks=lock_parents(directory);
    verify_private_workspace(directory);
    static_cast<void>(verify_chain_locked(directory,expected));
#else
    static_cast<void>(input);static_cast<void>(expected);
    throw std::runtime_error("Authenticated evidence history requires Windows");
#endif
}
EvidenceAnchor append_operation_evidence(const fs::path& input,const EvidenceAnchor& expected,const std::string& id){
#ifdef _WIN32
    const NativeMutationGuard guard;
    const auto directory=checked_absolute_path(input);
    const auto locks=lock_parents(directory);
    verify_private_workspace(directory);
    const auto seen=verify_chain_locked(directory,expected);
    if(expected.count==evidence_limit||seen.contains(id))
        throw std::runtime_error("Evidence history full or duplicate receipt");
    auto body=completed_record(directory,expected.count+1,expected.tip,id);
    const auto next=sha256_bytes(std::as_writable_bytes(std::span(body)));
    const auto record=write_intent(evidence_path(directory,expected.count+1),body);
    static_cast<void>(record);
    return {expected.count+1,next};
#else
    static_cast<void>(input);static_cast<void>(expected);static_cast<void>(id);
    throw std::runtime_error("Authenticated evidence history requires Windows");
#endif
}

std::vector<OperationEvidence> pending_operation_evidence(const fs::path& input,const EvidenceAnchor& expected){
#ifdef _WIN32
    const NativeMutationGuard guard;
    const auto directory=checked_absolute_path(input);
    const auto locks=lock_parents(directory);
    verify_private_workspace(directory);
    return pending_locked(directory,verify_chain_locked(directory,expected));
#else
    static_cast<void>(input);static_cast<void>(expected);
    throw std::runtime_error("Authenticated evidence history requires Windows");
#endif
}
RecoveryInventory inspect_recovery_inventory(const fs::path& input,const EvidenceAnchor& expected){
#ifdef _WIN32
    const NativeMutationGuard guard;
    const auto directory=checked_absolute_path(input);
    const auto locks=lock_parents(directory);
    verify_private_workspace(directory);
    const auto enrolled=verify_chain_locked(directory,expected);
    RecoveryInventory result;
    result.anchored_count=enrolled.size();
    result.pending_enrollment=pending_locked(directory,enrolled);
    std::size_t claims{};
    for(const auto& entry:fs::directory_iterator(directory)){
        if(entry.path().extension()!=".media-claim")continue;
        if(++claims>evidence_limit)throw std::runtime_error("Recovery inventory capacity exceeded");
        const auto id=entry.path().stem().string();
        const auto evidence=inspect_operation_evidence(directory,id);
        if(evidence.state==RecoveryReceiptState::invalid||evidence.state==RecoveryReceiptState::missing)
            throw std::runtime_error("Invalid recovery claim");
        if(evidence.state==RecoveryReceiptState::claimed)result.unresolved_claims.push_back(evidence);
    }
    std::ranges::sort(result.unresolved_claims,{},&OperationEvidence::request_id);
    std::ranges::sort(result.pending_enrollment,{},&OperationEvidence::request_id);
    return result;
#else
    static_cast<void>(input);static_cast<void>(expected);
    throw std::runtime_error("Authenticated recovery inventory requires Windows");
#endif
}
EvidenceAnchor reconcile_operation_tail(const fs::path& input,const EvidenceAnchor& previous,const std::string& id){
#ifdef _WIN32
    const NativeMutationGuard guard;
    const auto directory=checked_absolute_path(input);
    const auto locks=lock_parents(directory);
    verify_private_workspace(directory);
    if(previous.count>=evidence_limit)throw std::runtime_error("Evidence history capacity exhausted");
    const auto enrolled=verify_chain_locked(directory,previous,true);
    if(enrolled.contains(id))throw std::runtime_error("Duplicate history tail receipt");
    auto body=read_intent(evidence_path(directory,previous.count+1));
    if(body!=completed_record(directory,previous.count+1,previous.tip,id))
        throw std::runtime_error("History tail does not match approved receipt");
    EvidenceAnchor next{previous.count+1,sha256_bytes(std::as_writable_bytes(std::span(body)))};
    static_cast<void>(verify_chain_locked(directory,next));
    return next;
#else
    static_cast<void>(input);static_cast<void>(previous);static_cast<void>(id);
    throw std::runtime_error("Authenticated evidence history requires Windows");
#endif
}
namespace {
template<class Execute>
RecordedOperation record_after(const fs::path& directory,const std::string& id,
    const EvidenceAnchor& expected,Execute execute){
    // Verify before the mutation. A concurrent history change between this
    // check and enrollment is detected by the append, never overwritten.
    if(!pending_operation_evidence(directory,expected).empty())
        throw std::runtime_error("Completed operation requires history reconciliation before mutation");
    if(expected.count>=4096)throw std::runtime_error("Evidence history capacity exhausted before mutation");
    execute();
    try{return {true,append_operation_evidence(directory,expected,id),{}};}
    catch(const std::exception& e){return {false,expected,e.what()};}
    catch(...){return {false,expected,"Unknown history enrollment failure"};}
}
}
RecordedOperation execute_recorded_transfer(const TransferPlan& plan,const MutationApproval& approval,
    const EvidenceAnchor& expected,std::stop_token stop,TransferHook hook){
    return record_after(approval.receipt_directory,approval.request_id,expected,[&]{
        const RecoveryRequest request{approval.receipt_directory,approval.request_id,approval.expected_plan_sha256,approval.action};
        execute_transfer_impl(plan,stop,hook,&request);
    });
}
RecordedOperation execute_recorded_batch_rename(const BatchPlan& plan,const MutationApproval& approval,
    const EvidenceAnchor& expected,std::stop_token stop,BatchHook hook){
    return record_after(approval.receipt_directory,approval.request_id,expected,[&]{
        const RecoveryRequest request{approval.receipt_directory,approval.request_id,approval.expected_plan_sha256,approval.action};
        execute_batch_impl(plan,stop,hook,&request);
    });
}
RecordedOperation recover_recorded_transfer(const fs::path& journal,TransferGoal goal,
    const RecoveryRequest& request,const EvidenceAnchor& expected,std::stop_token stop,TransferHook hook){
    return record_after(request.receipt_directory,request.request_id,expected,[&]{
        recover_transfer_impl(journal,goal,stop,hook,&request);
    });
}
RecordedOperation recover_recorded_batch_rename(const fs::path& journal,BatchGoal goal,
    const RecoveryRequest& request,const EvidenceAnchor& expected,std::stop_token stop,BatchHook hook){
    return record_after(request.receipt_directory,request.request_id,expected,[&]{
        recover_batch_impl(journal,goal,stop,hook,&request);
    });
}

}
