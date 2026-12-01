#include "media/transaction.hpp"
#include "media/path_policy.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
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
std::string encode(const RenameEntry& entry) {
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
Handle write_intent(const fs::path& path, const std::string& content) {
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
    if (before.size == 0 || before.size > max_journal) throw std::runtime_error("Invalid intent size");
    std::string data(static_cast<std::size_t>(before.size), '\0');
    std::size_t total = 0;
    auto bytes = std::as_writable_bytes(std::span(data));
    while (total < data.size()) {
        const auto count = reader.read(bytes.subspan(total));
        if (!count) throw std::runtime_error("Truncated intent");
        total += count;
    }
    if (reader.identity() != before) throw std::runtime_error("Intent changed during read");
    return data;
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
}
#endif

void execute_journaled_rename(const RenameEntry& input, const fs::path& journal_path,
                             RenameHook hook) {
#ifdef _WIN32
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
    const auto name = entry.destination.native();
    const auto bytes = name.size() * sizeof(wchar_t);
    const auto length = sizeof(FILE_RENAME_INFO) + bytes + sizeof(wchar_t);
    std::vector<std::uint64_t> storage((length + sizeof(std::uint64_t) - 1) / sizeof(std::uint64_t));
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = nullptr;
    info->FileNameLength = static_cast<DWORD>(bytes);
    std::memcpy(info->FileName, name.c_str(), bytes + sizeof(wchar_t));
    if (!SetFileInformationByHandle(source.value, FileRenameInfo, info, static_cast<DWORD>(length)))
        fail_os("No-replace rename");
    if (hook) hook(RenameCheckpoint::file_renamed);
#else
    static_cast<void>(input);
    static_cast<void>(journal_path);
    static_cast<void>(hook);
    throw std::runtime_error("Journaled rename is only supported on Windows NTFS");
#endif
}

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
}
