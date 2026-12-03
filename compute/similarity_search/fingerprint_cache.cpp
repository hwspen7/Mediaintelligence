#include "similarity_search/fingerprint_cache.hpp"
#include "similarity_search/persistent_ann.hpp"
#ifdef MEDIA_ENABLE_FAULT_FIXTURES
#include "system_security/io_faults.hpp"
#include <cstdlib>
#endif
#include "system_security/path_policy.hpp"
#include "system_security/private_workspace.hpp"
#include "execution_runtime/resource_budget.hpp"
#include "execution_runtime/bounded_queue.hpp"
#include "execution_runtime/io_scheduler.hpp"
#include "execution_runtime/platform_resources.hpp"
#include <atomic>
#include "execution_runtime/worker_budget.hpp"
#include <thread>
#include <exception>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <map>
#include <queue>
#include <set>
#include <string_view>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>
#endif

namespace fs = std::filesystem;
namespace media {
namespace {
constexpr int application_id = 1296649812;
std::string utf8(const fs::path& path) {
    const auto bytes = path.u8string();
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}
// SQLite's default Windows VFS is limited to legacy path lengths.
struct DatabaseFilename {
    std::string name;
    const char* vfs{};
};
DatabaseFilename database_filename(const fs::path& path) {
#ifdef _WIN32
    // Reserve room for SQLite's journal/WAL/SHM suffixes.
    if(path.native().size()>=240){
        if(!sqlite3_vfs_find("win32-longpath"))
            throw std::runtime_error("SQLite long-path VFS unavailable");
        return {utf8(fs::path(win32_file_path(path))),"win32-longpath"};
    }
#endif
    return {utf8(path),nullptr};
}
std::string identity_key(const FileIdentity& id) {
    constexpr char hex[] = "0123456789abcdef";
    std::string key = std::to_string(id.volume) + ":";
    for (const auto byte : id.object) {
        key.push_back(hex[byte >> 4]);
        key.push_back(hex[byte & 15]);
    }
    key += ":" + std::to_string(id.size) + ":" + std::to_string(id.modified) +
           ":" + std::to_string(id.modified_fraction) + ":" + std::to_string(id.changed) +
           ":" + std::to_string(id.changed_fraction);
    return key;
}
bool digest_valid(const std::string& value) {
    return value.size() == 64 && std::ranges::all_of(value, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
bool existing_regular(const fs::path& path) {
    std::error_code ec;
#ifdef _WIN32
    const fs::path os_path(win32_file_path(path));
#else
    const auto& os_path=path;
#endif
    const auto status = fs::symlink_status(os_path, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        throw std::system_error(ec, "Inspect database path");
    if (status.type() == fs::file_type::not_found || ec == std::errc::no_such_file_or_directory)
        return false;
    if (!fs::is_regular_file(status) || fs::is_symlink(status))
        throw std::runtime_error("Database path is not an ordinary file");
#ifdef _WIN32
    const auto attrs = GetFileAttributesW(os_path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Database path is a reparse point or inaccessible");
#endif
    if (fs::hard_link_count(os_path) != 1)
        throw std::runtime_error("Database or sidecar is a hardlink alias");
    return true;
}
void validate_owned_header(const std::array<std::byte,100>& header){
    constexpr char magic[]="SQLite format 3";
    if(std::memcmp(header.data(),magic,sizeof(magic))!=0)
        throw std::runtime_error("Unrecognized database format");
    const auto read_u32=[&](std::size_t offset){
        std::uint32_t result{};
        for(std::size_t i=0;i<4;++i)result=(result<<8)|std::to_integer<std::uint32_t>(header[offset+i]);
        return result;
    };
    const auto version=read_u32(60);
    if(read_u32(68)!=static_cast<std::uint32_t>(application_id)||(version!=1u&&version!=2u))
        throw std::runtime_error("Unrecognized cache database header");
}
void require_owned_header(const fs::path& path,DatabaseOpenPolicy policy) {
#ifdef _WIN32
    if(policy==DatabaseOpenPolicy::trusted_shared){
        // The caller has already verified the private parent. This exception
        // to strict media sharing applies only to application-owned SQLite.
        struct Handle{
            HANDLE value;
            ~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
        };
        Handle file{CreateFileW(win32_file_path(path).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
        if(file.value==INVALID_HANDLE_VALUE)
            throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),"Open shared database header");
        FILE_BASIC_INFO basic{};FILE_STANDARD_INFO standard{};
        if(!GetFileInformationByHandleEx(file.value,FileBasicInfo,&basic,sizeof(basic))||
           !GetFileInformationByHandleEx(file.value,FileStandardInfo,&standard,sizeof(standard))||
           (basic.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||
           standard.NumberOfLinks!=1||standard.EndOfFile.QuadPart<100)
            throw std::runtime_error("Unsafe shared database file");
        std::array<std::byte,100> header{};
        DWORD actual{};
        if(!ReadFile(file.value,header.data(),static_cast<DWORD>(header.size()),&actual,nullptr)||
           actual!=static_cast<DWORD>(header.size()))
            throw std::runtime_error("Incomplete shared database header");
        validate_owned_header(header);
        // SQLite subsequently validates application ID and schema through its
        // own transaction/locking protocol. A concurrent checkpoint may
        // change the physical header; it is not a media identity snapshot.
        return;
    }
#else
    static_cast<void>(policy);
#endif
    FileReader reader(path);
    const auto initial=reader.identity();
    std::array<std::byte,100> header{};
    std::size_t total{};
    while(total<header.size()){
        const auto count=reader.read(std::span(header).subspan(total));
        if(!count)throw std::runtime_error("Unrecognized database header");
        total+=count;
    }
    validate_owned_header(header);
    if(reader.identity()!=initial)throw std::runtime_error("Cache header changed during preflight");
}

void check(sqlite3* db, int result, const char* operation) {
    if (result != SQLITE_OK)
        throw DatabaseError(result,std::string(operation) + ": " + sqlite3_errmsg(db));
}
void execute(sqlite3* db, const char* sql) {
    check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr), "Database statement");
}
class Statement {
    sqlite3* db_;
public:
    sqlite3_stmt* value{};
    Statement(sqlite3* db, const char* sql) : db_(db) {
        check(db_, sqlite3_prepare_v2(db_, sql, -1, &value, nullptr), "Prepare database statement");
    }
    ~Statement() { sqlite3_finalize(value); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    void bind(int index, const std::string& text) {
        if (text.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
            throw std::runtime_error("Database parameter is too long");
        check(db_, sqlite3_bind_text(value, index, text.data(), static_cast<int>(text.size()),
                                    SQLITE_TRANSIENT), "Bind database parameter");
    }
    void bind(int index, sqlite3_int64 number) {
        check(db_, sqlite3_bind_int64(value, index, number), "Bind integer");
    }
    void reset() {
        check(db_, sqlite3_reset(value), "Reset statement");
        check(db_, sqlite3_clear_bindings(value), "Clear statement");
    }
    void bind_blob(int index, const std::string& bytes) {
        if (bytes.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
            throw std::runtime_error("Feature payload too large");
        check(db_, sqlite3_bind_blob(value, index, bytes.data(), static_cast<int>(bytes.size()),
                                    SQLITE_TRANSIENT), "Bind feature payload");
    }
    int step() {
        const auto result = sqlite3_step(value);
        if (result != SQLITE_ROW && result != SQLITE_DONE)
            check(db_, result, "Execute database statement");
        return result;
    }
};
int scalar_int(sqlite3* db, const char* sql) {
    Statement stmt(db, sql);
    if (stmt.step() != SQLITE_ROW) throw std::runtime_error("Missing database metadata");
    return sqlite3_column_int(stmt.value, 0);
}
std::string column_text(sqlite3_stmt* stmt, int index) {
    const auto* text = sqlite3_column_text(stmt, index);
    const auto size = sqlite3_column_bytes(stmt, index);
    if (!text || size < 0) throw std::runtime_error("Invalid database value");
    return std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(size));
}
std::string normalized_schema(std::string value) {
    value.erase(std::remove_if(value.begin(), value.end(), [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }), value.end());
    return value;
}
void require_known_schema(sqlite3* db,bool complete=false) {
    const std::map<std::string, std::string> expected{
        {"fingerprints", "CREATE TABLE fingerprints(path TEXT PRIMARY KEY, identity TEXT NOT NULL, digest TEXT NOT NULL CHECK(length(digest)=64)) WITHOUT ROWID"},
        {"media_roots", "CREATE TABLE media_roots(root TEXT PRIMARY KEY, generation INTEGER NOT NULL CHECK(generation>0)) WITHOUT ROWID"},
        {"media_diagnostics", "CREATE TABLE media_diagnostics(sequence INTEGER PRIMARY KEY CHECK(sequence>0),operation INTEGER NOT NULL CHECK(operation BETWEEN 0 AND 1),outcome INTEGER NOT NULL CHECK(outcome BETWEEN 0 AND 3),items INTEGER NOT NULL CHECK(items>=0),elapsed INTEGER NOT NULL CHECK(elapsed>=0),native_code INTEGER NOT NULL) WITHOUT ROWID"},
        {"media_feature_jobs", "CREATE TABLE media_feature_jobs(id TEXT PRIMARY KEY,manifest TEXT NOT NULL CHECK(length(manifest)=64),total INTEGER NOT NULL CHECK(total BETWEEN 1 AND 100000),completed INTEGER NOT NULL CHECK(completed BETWEEN 0 AND total)) WITHOUT ROWID"},
        {"media_external_state", "CREATE TABLE media_external_state(id INTEGER PRIMARY KEY CHECK(id=1),generation INTEGER NOT NULL CHECK(generation>0),root TEXT NOT NULL) WITHOUT ROWID"},
        {"media_external_candidates", "CREATE TABLE media_external_candidates(digest TEXT NOT NULL,path TEXT NOT NULL,identity TEXT NOT NULL,PRIMARY KEY(digest,path)) WITHOUT ROWID"},
        {"media_external_members", "CREATE TABLE media_external_members(digest TEXT NOT NULL,object TEXT NOT NULL,path TEXT NOT NULL,identity TEXT NOT NULL,PRIMARY KEY(digest,object)) WITHOUT ROWID"},
        {"media_settings", "CREATE TABLE media_settings(id INTEGER PRIMARY KEY CHECK(id=1),generation INTEGER NOT NULL CHECK(generation>0),workers INTEGER NOT NULL CHECK(workers BETWEEN 1 AND 64),io_global INTEGER NOT NULL CHECK(io_global BETWEEN 1 AND 64),io_volume INTEGER NOT NULL CHECK(io_volume BETWEEN 1 AND io_global),database_pages INTEGER NOT NULL CHECK(database_pages BETWEEN 256 AND 2147483647)) WITHOUT ROWID"},
        {"media_features", "CREATE TABLE media_features(content TEXT NOT NULL,model TEXT NOT NULL,preprocessing TEXT NOT NULL,dimensions INTEGER NOT NULL CHECK(dimensions BETWEEN 1 AND 65536),payload BLOB NOT NULL CHECK(length(payload)=dimensions*4),PRIMARY KEY(content,model,preprocessing,dimensions)) WITHOUT ROWID"},
        {"media_inventory", "CREATE TABLE media_inventory(root TEXT NOT NULL REFERENCES media_roots(root), path TEXT NOT NULL,kind INTEGER NOT NULL CHECK(kind BETWEEN 0 AND 2), size TEXT NOT NULL,identity TEXT NOT NULL, generation INTEGER NOT NULL CHECK(generation>0),PRIMARY KEY(root,path)) WITHOUT ROWID"}
    };
    std::map<std::string, bool> seen;
    Statement rows(db, "SELECT type,name,sql FROM sqlite_master ORDER BY name");
    while (rows.step() == SQLITE_ROW) {
        const auto type = column_text(rows.value, 0);
        const auto name = column_text(rows.value, 1);
        const auto found = expected.find(name);
        if (type != "table" || found == expected.end() ||
            normalized_schema(column_text(rows.value, 2)) != normalized_schema(found->second) ||
            !seen.emplace(name, true).second)
            throw std::runtime_error("Unexpected cache database schema object");
    }
    if (!seen.contains("fingerprints") ||
        seen.contains("media_roots") != seen.contains("media_inventory") ||
        (complete&&seen.size()!=expected.size()))
        throw std::runtime_error("Incomplete cache database schema");
}
void require_integrity(sqlite3* db) {
    Statement check_db(db, "PRAGMA quick_check(1)");
    if (check_db.step() != SQLITE_ROW || column_text(check_db.value, 0) != "ok" ||
        check_db.step() != SQLITE_DONE)
        throw std::runtime_error("Cache database failed integrity check");
}
void check_cancelled(std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
}
}

struct FingerprintCache::State {
    sqlite3* db{};
    fs::path path;
    std::mutex lock;
    ~State() { if (db) sqlite3_close(db); }
};

FingerprintCache::FingerprintCache(const fs::path& input,DatabaseOpenPolicy policy) : state_(std::make_unique<State>()) {
    const auto database = checked_absolute_path(input);
    state_->path = database;
    require_real_directory_chain(database.parent_path());
    if (database.extension() != ".sqlite")
        throw std::runtime_error("Cache database must have the .sqlite extension");
    if(policy!=DatabaseOpenPolicy::exclusive_preflight&&policy!=DatabaseOpenPolicy::trusted_shared)
        throw std::invalid_argument("Invalid database open policy");
    if(policy==DatabaseOpenPolicy::trusted_shared)verify_private_workspace(database.parent_path());
    const bool exists = existing_regular(database);
    if (exists) require_owned_header(database,policy);
    auto wal = database;
    wal += "-wal";
    auto shm = database;
    shm += "-shm";
    auto journal = database;
    journal += "-journal";
    const bool has_wal = existing_regular(wal);
    const bool has_shm = existing_regular(shm);
    const bool has_journal = existing_regular(journal);
    if (!exists && (has_wal || has_shm || has_journal))
        throw std::runtime_error("Unexpected database sidecar");
    const auto filename = database_filename(database);
    const auto status = sqlite3_open_v2(filename.name.c_str(), &state_->db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX | (exists ? 0 : SQLITE_OPEN_CREATE), filename.vfs);
    if (status != SQLITE_OK)
        throw std::runtime_error(state_->db ? sqlite3_errmsg(state_->db) : "Open cache failed");
    auto* db = state_->db;
    check(db, sqlite3_busy_timeout(db, 5000), "Set database timeout");
    execute(db, "PRAGMA trusted_schema=OFF");
    const auto actual_id = scalar_int(db, "PRAGMA application_id");
    if (exists) {
        if (actual_id != application_id || (scalar_int(db, "PRAGMA user_version") != 1 && scalar_int(db, "PRAGMA user_version") != 2))
            throw std::runtime_error("Unrecognized cache database");
    } else {
        if (actual_id != 0 || scalar_int(db, "SELECT count(*) FROM sqlite_master") != 0)
            throw std::runtime_error("Refusing to claim an existing database");
        execute(db, "BEGIN IMMEDIATE");
        try {
            execute(db, "CREATE TABLE fingerprints(path TEXT PRIMARY KEY, identity TEXT NOT NULL, "
                        "digest TEXT NOT NULL CHECK(length(digest)=64)) WITHOUT ROWID");
            execute(db, "PRAGMA application_id=1296649812");
            execute(db, "PRAGMA user_version=1");
            execute(db, "COMMIT");
        } catch (...) {
            static_cast<void>(sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr));
            throw;
        }
    }
    const bool current_schema=scalar_int(db,"PRAGMA user_version")==2;
    require_known_schema(db,current_schema);
    require_integrity(db);
    {
        Statement mode(db, "PRAGMA journal_mode=WAL");
        if (mode.step() != SQLITE_ROW || column_text(mode.value, 0) != "wal")
            throw std::runtime_error("Cache WAL unavailable");
    }
    execute(db, "PRAGMA synchronous=FULL");
    Statement validate(db, "SELECT path, identity, digest FROM fingerprints LIMIT 0");
    static_cast<void>(validate.step());
    execute(db, "PRAGMA foreign_keys=ON");
    if(!current_schema){
    execute(db, "BEGIN IMMEDIATE");
    try {
        execute(db, "CREATE TABLE IF NOT EXISTS media_roots("
                    "root TEXT PRIMARY KEY, generation INTEGER NOT NULL CHECK(generation>0)) WITHOUT ROWID");
        execute(db, "CREATE TABLE IF NOT EXISTS media_inventory("
                    "root TEXT NOT NULL REFERENCES media_roots(root), path TEXT NOT NULL,"
                    "kind INTEGER NOT NULL CHECK(kind BETWEEN 0 AND 2), size TEXT NOT NULL,"
                    "identity TEXT NOT NULL, generation INTEGER NOT NULL CHECK(generation>0),"
                    "PRIMARY KEY(root,path)) WITHOUT ROWID");
        execute(db, "CREATE TABLE IF NOT EXISTS media_diagnostics(sequence INTEGER PRIMARY KEY CHECK(sequence>0),operation INTEGER NOT NULL CHECK(operation BETWEEN 0 AND 1),outcome INTEGER NOT NULL CHECK(outcome BETWEEN 0 AND 3),items INTEGER NOT NULL CHECK(items>=0),elapsed INTEGER NOT NULL CHECK(elapsed>=0),native_code INTEGER NOT NULL) WITHOUT ROWID");
        execute(db, "CREATE TABLE IF NOT EXISTS media_feature_jobs(id TEXT PRIMARY KEY,manifest TEXT NOT NULL CHECK(length(manifest)=64),total INTEGER NOT NULL CHECK(total BETWEEN 1 AND 100000),completed INTEGER NOT NULL CHECK(completed BETWEEN 0 AND total)) WITHOUT ROWID");
        execute(db, "CREATE TABLE IF NOT EXISTS media_external_state(id INTEGER PRIMARY KEY CHECK(id=1),generation INTEGER NOT NULL CHECK(generation>0),root TEXT NOT NULL) WITHOUT ROWID");
        execute(db, "CREATE TABLE IF NOT EXISTS media_external_candidates(digest TEXT NOT NULL,path TEXT NOT NULL,identity TEXT NOT NULL,PRIMARY KEY(digest,path)) WITHOUT ROWID");
        execute(db, "CREATE TABLE IF NOT EXISTS media_external_members(digest TEXT NOT NULL,object TEXT NOT NULL,path TEXT NOT NULL,identity TEXT NOT NULL,PRIMARY KEY(digest,object)) WITHOUT ROWID");
        execute(db, "CREATE TABLE IF NOT EXISTS media_settings(id INTEGER PRIMARY KEY CHECK(id=1),generation INTEGER NOT NULL CHECK(generation>0),workers INTEGER NOT NULL CHECK(workers BETWEEN 1 AND 64),io_global INTEGER NOT NULL CHECK(io_global BETWEEN 1 AND 64),io_volume INTEGER NOT NULL CHECK(io_volume BETWEEN 1 AND io_global),database_pages INTEGER NOT NULL CHECK(database_pages BETWEEN 256 AND 2147483647)) WITHOUT ROWID");
        execute(db, "CREATE TABLE IF NOT EXISTS media_features(content TEXT NOT NULL,model TEXT NOT NULL,preprocessing TEXT NOT NULL,dimensions INTEGER NOT NULL CHECK(dimensions BETWEEN 1 AND 65536),payload BLOB NOT NULL CHECK(length(payload)=dimensions*4),PRIMARY KEY(content,model,preprocessing,dimensions)) WITHOUT ROWID");
        require_known_schema(db,true);
        execute(db,"PRAGMA user_version=2");
#ifdef MEDIA_ENABLE_FAULT_FIXTURES
        if(testing::ScopedIoFault::hit(testing::IoFault::migration_exit))std::_Exit(90);
#endif
        execute(db, "COMMIT");
    } catch (...) {
        static_cast<void>(sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr));
        throw;
    }
    }
    require_known_schema(db,true);
    {
        Statement foreign_keys(db, "PRAGMA foreign_key_check");
        if (foreign_keys.step() != SQLITE_DONE)
            throw std::runtime_error("Cache database has invalid references");
    }
    Statement validate_inventory(db,
        "SELECT root,path,kind,size,identity,generation FROM media_inventory LIMIT 0");
    static_cast<void>(validate_inventory.step());
}
FingerprintCache::~FingerprintCache() = default;

CachedFingerprint FingerprintCache::get(const fs::path& input, std::stop_token stop, CacheReadPolicy policy) {
    if(policy!=CacheReadPolicy::hint_only&&policy!=CacheReadPolicy::verify_digest)
        throw std::invalid_argument("Invalid cache read policy");
    check_cancelled(stop);
    const auto path = checked_absolute_path(input);
    FileReader reader(path);
    const auto initial = reader.identity();
    const auto key = identity_key(initial);
    const auto name = utf8(path);
    std::optional<std::string> cached;
    {
        std::lock_guard guard(state_->lock);
        Statement stmt(state_->db, "SELECT digest FROM fingerprints WHERE path=? AND identity=?");
        stmt.bind(1, name);
        stmt.bind(2, key);
        if (stmt.step() == SQLITE_ROW) {
            auto value = column_text(stmt.value, 0);
            if (digest_valid(value)) cached = std::move(value);
        }
    }
    check_cancelled(stop);
    if (cached && policy==CacheReadPolicy::hint_only) {
        FileReader current(path);
        if (reader.identity() != initial || current.identity() != initial)
            throw std::runtime_error("File changed during cache lookup");
        return {{initial, std::move(*cached)}, true, false};
    }
    auto result = fingerprint(path, stop);
    if (result.identity != initial || reader.identity() != initial)
        throw std::runtime_error("File changed during cache population");
    check_cancelled(stop);
    if(cached && *cached==result.sha256)return {std::move(result),true,true};
    {
        std::lock_guard guard(state_->lock);
        Statement stmt(state_->db, "INSERT OR REPLACE INTO fingerprints(path,identity,digest) VALUES(?,?,?)");
        stmt.bind(1, name);
        stmt.bind(2, key);
        stmt.bind(3, result.sha256);
        if (stmt.step() != SQLITE_DONE) throw std::runtime_error("Cache write did not complete");
    }
    return {std::move(result), false, true};
}

namespace {
class DatabaseTransaction {
    sqlite3* db_;
    bool committed_{};
public:
    DatabaseTransaction(sqlite3* db, const char* begin) : db_(db) { execute(db_, begin); }
    ~DatabaseTransaction() {
        if (!committed_) static_cast<void>(sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr));
    }
    DatabaseTransaction(const DatabaseTransaction&) = delete;
    DatabaseTransaction& operator=(const DatabaseTransaction&) = delete;
    void commit() { execute(db_, "COMMIT"); committed_ = true; }
};
sqlite3_int64 generation_of(sqlite3* db, const std::string& root) {
    Statement stmt(db, "SELECT generation FROM media_roots WHERE root=?");
    stmt.bind(1, root);
    if (stmt.step() == SQLITE_DONE) return 0;
    const auto value = sqlite3_column_int64(stmt.value, 0);
    if (value <= 0) throw std::runtime_error("Invalid inventory generation");
    return value;
}
void done(Statement& stmt) {
    if (stmt.step() != SQLITE_DONE) throw std::runtime_error("Unexpected database result");
}
std::uintmax_t parse_size(const std::string& value) {
    std::uintmax_t number{};
    const auto result = std::from_chars(value.data(), value.data() + value.size(), number);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size())
        throw std::runtime_error("Invalid indexed file size");
    return number;
}
fs::path from_utf8(const std::string& value) {
    const auto* first = reinterpret_cast<const char8_t*>(value.data());
    return fs::path(std::u8string(first, first + value.size()));
}
void require_database_outside(const fs::path& db, const fs::path& root) {
    for (auto parent = db.parent_path(); !parent.empty();) {
        if (fs::equivalent(root, parent))
            throw std::runtime_error("Index database must be outside the media root");
        const auto next = parent.parent_path();
        if (next == parent) break;
        parent = next;
    }
}
}

IndexRefresh FingerprintCache::refresh_inventory(const fs::path& input, std::stop_token stop,
                                                  const IndexProgress& progress) {
    IndexRefresh report;
    try {
        check_cancelled(stop);
        const auto root = checked_absolute_path(input);
        require_real_directory_chain(root);
        require_database_outside(state_->path, root);
        const auto name = utf8(root);
        std::lock_guard guard(state_->lock);
        auto* db = state_->db;
        DatabaseTransaction transaction(db, "BEGIN IMMEDIATE");
        const auto previous = generation_of(db, name);
        if (previous == (std::numeric_limits<sqlite3_int64>::max)())
            throw std::runtime_error("Inventory generation exhausted");
        const auto generation = previous + 1;
        {
            Statement update(db, "INSERT OR REPLACE INTO media_roots(root,generation) VALUES(?,?)");
            // Updating the parent row without replacement avoids foreign key cascades.
            if (previous) {
                Statement existing(db, "UPDATE media_roots SET generation=? WHERE root=?");
                existing.bind(1, generation);
                existing.bind(2, name);
                done(existing);
            } else {
                update.bind(1, name);
                update.bind(2, generation);
                done(update);
            }
        }
        Statement lookup(db, "SELECT identity,kind,size FROM media_inventory WHERE root=? AND path=?");
        Statement store(db, "INSERT OR REPLACE INTO media_inventory(root,path,kind,size,identity,generation)"
                            " VALUES(?,?,?,?,?,?)");
        const auto summary = scan_stream(root, [&](const MediaFile& file) {
            check_cancelled(stop);
            FileReader reader(file.path);
            const auto identity = reader.identity();
            if (identity.size != file.size) throw std::runtime_error("Indexed file changed since scan");
            const auto path = utf8(file.path);
            const auto key = identity_key(identity);
            const auto size = std::to_string(file.size);
            const auto kind = static_cast<sqlite3_int64>(file.kind);
            lookup.bind(1, name);
            lookup.bind(2, path);
            if (lookup.step() == SQLITE_ROW) {
                if (column_text(lookup.value, 0) == key &&
                    sqlite3_column_int64(lookup.value, 1) == kind &&
                    column_text(lookup.value, 2) == size) ++report.unchanged;
                else ++report.changed;
            } else ++report.added;
            lookup.reset();
            store.bind(1, name);
            store.bind(2, path);
            store.bind(3, kind);
            store.bind(4, size);
            store.bind(5, key);
            store.bind(6, generation);
            done(store);
            store.reset();
            if (reader.identity() != identity) throw std::runtime_error("Indexed file changed during refresh");
            if (progress) progress(file);
            check_cancelled(stop);
            return true;
        }, stop);
        report.skipped_links = summary.skipped_links;
        report.issues = summary.issues;
        if (summary.issue_count > report.issues.size())
            report.issues.push_back({root, "Additional scan errors omitted"});
        if (summary.cancelled) throw Cancelled{};
        if (!summary.complete()) {
            report.added = report.changed = report.unchanged = report.removed = 0;
            return report;
        }
        check_cancelled(stop);
        Statement prune(db, "DELETE FROM media_inventory WHERE root=? AND generation<>?");
        prune.bind(1, name);
        prune.bind(2, generation);
        done(prune);
        const auto removed = sqlite3_changes(db);
        if (removed < 0) throw std::runtime_error("Invalid inventory change count");
        report.removed = static_cast<std::size_t>(removed);
        check_cancelled(stop);
        transaction.commit();
        report.generation = static_cast<std::uint64_t>(generation);
        report.published = true;
    } catch (const Cancelled&) {
        report.cancelled = true;
    } catch (const std::exception& error) {
        report.issues.push_back({input, error.what()});
    }
    if (!report.published) {
        report.added = report.changed = report.unchanged = report.removed = 0;
    }
    return report;
}
MediaSnapshot FingerprintCache::inventory_snapshot(const fs::path& input) const {
    const auto root = utf8(checked_absolute_path(input));
    std::lock_guard guard(state_->lock);
    auto* db = state_->db;
    DatabaseTransaction transaction(db, "BEGIN");
    MediaSnapshot result;
    const auto generation = generation_of(db, root);
    if (generation) {
        result.exists = true;
        result.generation = static_cast<std::uint64_t>(generation);
        Statement rows(db, "SELECT path,kind,size,identity FROM media_inventory "
                           "WHERE root=? AND generation=? ORDER BY path");
        rows.bind(1, root);
        rows.bind(2, generation);
        while (rows.step() == SQLITE_ROW) {
            const auto kind = sqlite3_column_int64(rows.value, 1);
            if (kind < 0 || kind > 2) throw std::runtime_error("Invalid indexed media kind");
            result.files.push_back({{from_utf8(column_text(rows.value, 0)),
                static_cast<MediaKind>(kind), parse_size(column_text(rows.value, 2))},
                column_text(rows.value, 3)});
        }
    }
    transaction.commit();
    return result;
}

InventoryPage FingerprintCache::inventory_page(const InventoryCursor& cursor, std::size_t limit) const {
    if (limit == 0 || limit > 4096 || (!cursor.generation && !cursor.after_path.empty()) ||
        cursor.after_path.find('\0') != std::string::npos)
        throw std::invalid_argument("Invalid inventory page request");
    const auto root_path = checked_absolute_path(cursor.root);
    const auto root = utf8(root_path);
    std::lock_guard guard(state_->lock);
    auto* db = state_->db;
    DatabaseTransaction transaction(db, "BEGIN");
    InventoryPage page;
    page.next.root = root_path;
    const auto generation = generation_of(db, root);
    if (cursor.generation && cursor.generation != static_cast<std::uint64_t>(generation))
        throw std::runtime_error("Inventory cursor is stale; restart pagination");
    if (generation) {
        page.exists = true;
        page.next.generation = static_cast<std::uint64_t>(generation);
        page.next.after_path = cursor.after_path;
        Statement rows(db, "SELECT path,kind,size,identity FROM media_inventory "
            "WHERE root=? AND generation=? AND path>? ORDER BY path LIMIT ?");
        rows.bind(1, root);
        rows.bind(2, generation);
        rows.bind(3, cursor.after_path);
        rows.bind(4, static_cast<sqlite3_int64>(limit + 1));
        page.files.reserve(limit);
        while (rows.step() == SQLITE_ROW) {
            if (page.files.size() == limit) {
                page.has_more = true;
                break;
            }
            auto path = column_text(rows.value, 0);
            const auto kind = sqlite3_column_int64(rows.value, 1);
            if (kind < 0 || kind > 2) throw std::runtime_error("Invalid indexed media kind");
            page.files.push_back({{from_utf8(path), static_cast<MediaKind>(kind),
                                  parse_size(column_text(rows.value, 2))},
                                  column_text(rows.value, 3)});
            page.next.after_path = std::move(path);
        }
    }
    transaction.commit();
    return page;
}

namespace {
void bind_feature_key(Statement& stmt, int first, const FeatureKey& key) {
    validate_feature_key(key);
    stmt.bind(first, key.model_sha256);
    stmt.bind(first+1, key.preprocessing);
    stmt.bind(first+2, static_cast<sqlite3_int64>(key.dimensions));
}
void require_content_digest(const std::string& digest) {
    if (!digest_valid(digest)) throw std::invalid_argument("Invalid content digest");
}
}
void FingerprintCache::store_feature(const std::string& content, const FeatureKey& key,
                                     std::span<const float> values) {
    require_content_digest(content);
    const auto payload=encode_feature(key,values);
    std::lock_guard guard(state_->lock);
    Statement stmt(state_->db, "INSERT OR REPLACE INTO media_features(content,model,preprocessing,dimensions,payload) VALUES(?,?,?,?,?)");
    stmt.bind(1,content);
    bind_feature_key(stmt,2,key);
    stmt.bind_blob(5,payload);
    done(stmt);
}
std::optional<std::vector<float>> FingerprintCache::load_feature(
    const std::string& content,const FeatureKey& key) const {
    require_content_digest(content);
    std::lock_guard guard(state_->lock);
    Statement stmt(state_->db, "SELECT payload FROM media_features WHERE content=? AND model=? AND preprocessing=? AND dimensions=?");
    stmt.bind(1,content);
    bind_feature_key(stmt,2,key);
    if(stmt.step()==SQLITE_DONE) return std::nullopt;
    if(sqlite3_column_type(stmt.value,0)!=SQLITE_BLOB ||
       sqlite3_column_bytes(stmt.value,0)!=static_cast<int>(key.dimensions*4))
        throw std::runtime_error("Invalid stored feature payload");
    const auto* bytes=static_cast<const char*>(sqlite3_column_blob(stmt.value,0));
    if(!bytes) throw std::runtime_error("Missing feature payload");
    return decode_feature(key,std::string_view(bytes,key.dimensions*4));
}
std::size_t FingerprintCache::prune_features(const FeatureKey& key,std::size_t limit) {
    validate_feature_key(key);
    if(!limit || limit>4096) throw std::invalid_argument("Invalid prune limit");
    std::lock_guard guard(state_->lock);
    Statement stmt(state_->db,
        "DELETE FROM media_features WHERE model=? AND preprocessing=? AND dimensions=? AND content IN "
        "(SELECT content FROM media_features WHERE model=? AND preprocessing=? AND dimensions=? ORDER BY content LIMIT ?)");
    bind_feature_key(stmt,1,key);
    bind_feature_key(stmt,4,key);
    stmt.bind(7,static_cast<sqlite3_int64>(limit));
    done(stmt);
    return static_cast<std::size_t>(sqlite3_changes(state_->db));
}
void FingerprintCache::verify_database() const {
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN");
    require_known_schema(state_->db);
    require_integrity(state_->db);
    Statement foreign_keys(state_->db,"PRAGMA foreign_key_check");
    if(foreign_keys.step()!=SQLITE_DONE) throw std::runtime_error("Invalid database references");
    transaction.commit();
}

namespace {
std::uint64_t nonnegative_scalar(sqlite3* db,const char* sql) {
    Statement stmt(db,sql);
    if(stmt.step()!=SQLITE_ROW || sqlite3_column_type(stmt.value,0)!=SQLITE_INTEGER)
        throw std::runtime_error("Invalid database counter");
    const auto value=sqlite3_column_int64(stmt.value,0);
    if(value<0)throw std::runtime_error("Negative database counter");
    return static_cast<std::uint64_t>(value);
}
std::uint64_t feature_bytes(sqlite3* db) {
    return nonnegative_scalar(db,"SELECT coalesce(sum(length(payload)),0) FROM media_features");
}
std::vector<float> feature_column(sqlite3_stmt* stmt,int column,const FeatureKey& key) {
    if(sqlite3_column_type(stmt,column)!=SQLITE_BLOB ||
       sqlite3_column_bytes(stmt,column)!=static_cast<int>(key.dimensions*4))
        throw std::runtime_error("Invalid stored feature payload");
    const auto* bytes=static_cast<const char*>(sqlite3_column_blob(stmt,column));
    if(!bytes)throw std::runtime_error("Missing feature payload");
    return decode_feature(key,std::string_view(bytes,key.dimensions*4));
}
bool better_match(const FeatureMatch& a,const FeatureMatch& b) {
    return a.similarity>b.similarity ||
        (a.similarity==b.similarity && a.content_sha256<b.content_sha256);
}
}
namespace {
void validate_feature_batch(const FeatureKey& key,std::span<const FeatureRecord> records,
                            std::uint64_t quota,std::stop_token stop){
    validate_feature_key(key);
    if(records.empty()||records.size()>1024||!quota||
       records.size()*key.dimensions*4>64ull*1024*1024)
        throw std::invalid_argument("Invalid feature batch or quota");
    std::set<std::string> seen;
    for(const auto& row:records) {
        check_cancelled(stop);
        require_content_digest(row.content_sha256);
        if(!seen.insert(row.content_sha256).second)throw std::invalid_argument("Repeated feature key");
        // Validate every row before holding the database writer.
        static_cast<void>(encode_feature(key,row.values));
    }
}
void write_feature_batch(sqlite3* db,const FeatureKey& key,std::span<const FeatureRecord> records,
                         std::uint64_t quota,std::stop_token stop){
    auto used=feature_bytes(db);
    Statement lookup(db,"SELECT length(payload) FROM media_features WHERE content=? AND model=? AND preprocessing=? AND dimensions=?");
    Statement store(db,"INSERT OR REPLACE INTO media_features(content,model,preprocessing,dimensions,payload) VALUES(?,?,?,?,?)");
    for(const auto& row:records) {
        check_cancelled(stop);
        const auto payload=encode_feature(key,row.values);
        lookup.bind(1,row.content_sha256);bind_feature_key(lookup,2,key);
        if(lookup.step()==SQLITE_ROW) {
            const auto previous=sqlite3_column_int64(lookup.value,0);
            if(previous!=static_cast<sqlite3_int64>(payload.size()) ||
               static_cast<std::uint64_t>(previous)>used)
                throw std::runtime_error("Invalid existing feature size");
            used-=static_cast<std::uint64_t>(previous);
        }
        lookup.reset();
        if(used>quota||payload.size()>quota-used)
            throw std::runtime_error("Feature payload quota exceeded");
        used+=payload.size();
        store.bind(1,row.content_sha256);bind_feature_key(store,2,key);
        store.bind_blob(5,payload);done(store);store.reset();
    }
    check_cancelled(stop);
}
std::string feature_job_manifest(const FeatureJob& job,std::stop_token stop){
    validate_feature_key(job.key);
    if(job.id.size()!=32||!std::ranges::all_of(job.id,[](char c){
        return (c>='0'&&c<='9')||(c>='a'&&c<='f');
    })||job.inputs.empty()||job.inputs.size()>100000)
        throw std::invalid_argument("Invalid feature job manifest");
    std::set<std::string> unique;
    std::string canonical="MEDIA_FEATURE_JOB\n"+job.id+"\n"+job.key.model_sha256+"\n"+
        job.key.preprocessing+"\n"+std::to_string(job.key.dimensions)+"\n"+
        std::to_string(job.inputs.size())+"\n";
    canonical.reserve(canonical.size()+job.inputs.size()*65);
    for(const auto& input:job.inputs){
        check_cancelled(stop);
        require_content_digest(input);
        if(!unique.insert(input).second)throw std::invalid_argument("Repeated feature job input");
        canonical+=input;canonical+='\n';
    }
    return sha256_bytes(std::as_writable_bytes(std::span(canonical)));
}
FeatureJobProgress read_job(sqlite3* db,const FeatureJob& job,const std::string& digest){
    Statement query(db,"SELECT manifest,total,completed FROM media_feature_jobs WHERE id=?");
    query.bind(1,job.id);
    if(query.step()!=SQLITE_ROW||column_text(query.value,0)!=digest||
       sqlite3_column_type(query.value,1)!=SQLITE_INTEGER||
       sqlite3_column_type(query.value,2)!=SQLITE_INTEGER)
        throw std::runtime_error("Missing or mismatched feature job");
    const auto total=sqlite3_column_int64(query.value,1),completed=sqlite3_column_int64(query.value,2);
    if(total!=static_cast<sqlite3_int64>(job.inputs.size())||completed<0||completed>total)
        throw std::runtime_error("Invalid feature job cursor");
    return {static_cast<std::size_t>(completed),static_cast<std::size_t>(total)};
}
void verify_job_prefix(sqlite3* db,const FeatureJob& job,std::size_t completed,std::stop_token stop){
    Statement query(db,"SELECT payload FROM media_features WHERE content=? AND model=? AND preprocessing=? AND dimensions=?");
    for(std::size_t i=0;i<completed;++i){
        check_cancelled(stop);
        query.bind(1,job.inputs[i]);bind_feature_key(query,2,job.key);
        if(query.step()!=SQLITE_ROW)throw std::runtime_error("Committed feature prefix is missing; rebuild job");
        static_cast<void>(feature_column(query.value,0,job.key));
        query.reset();
    }
}
}
void FingerprintCache::store_features(const FeatureKey& key,std::span<const FeatureRecord> records,
                                    std::uint64_t quota,std::stop_token stop) {
    validate_feature_batch(key,records,quota,stop);
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN IMMEDIATE");
    write_feature_batch(state_->db,key,records,quota,stop);
    transaction.commit();
}
void FingerprintCache::create_feature_job(const FeatureJob& job,std::stop_token stop){
    const auto digest=feature_job_manifest(job,stop);
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN IMMEDIATE");
    if(nonnegative_scalar(state_->db,"SELECT count(*) FROM media_feature_jobs")>=4096)
        throw std::runtime_error("Feature job count exceeds policy");
    Statement insert(state_->db,"INSERT INTO media_feature_jobs VALUES(?,?,?,0)");
    insert.bind(1,job.id);insert.bind(2,digest);insert.bind(3,static_cast<sqlite3_int64>(job.inputs.size()));
    done(insert);check_cancelled(stop);transaction.commit();
}
FeatureJobProgress FingerprintCache::resume_feature_job(const FeatureJob& job,std::stop_token stop) const{
    const auto digest=feature_job_manifest(job,stop);
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN");
    const auto progress=read_job(state_->db,job,digest);
    verify_job_prefix(state_->db,job,progress.completed,stop);
    check_cancelled(stop);transaction.commit();return progress;
}
FeatureJobProgress FingerprintCache::commit_feature_job_chunk(const FeatureJob& job,
    std::size_t expected_offset,std::span<const FeatureRecord> records,std::uint64_t quota,std::stop_token stop){
    const auto digest=feature_job_manifest(job,stop);
    validate_feature_batch(job.key,records,quota,stop);
    if(expected_offset>job.inputs.size()||records.size()>job.inputs.size()-expected_offset)
        throw std::invalid_argument("Chunk exceeds feature manifest");
    for(std::size_t i=0;i<records.size();++i)
        if(records[i].content_sha256!=job.inputs[expected_offset+i])
            throw std::invalid_argument("Feature chunk differs from manifest");
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN IMMEDIATE");
    auto progress=read_job(state_->db,job,digest);
    if(progress.completed!=expected_offset)throw std::runtime_error("Stale feature job cursor");
    // Verify the prefix at the explicit reopen boundary. This transaction only
    // validates its own chunk; pruning concurrently invalidates later resume.
    write_feature_batch(state_->db,job.key,records,quota,stop);
    progress.completed+=records.size();
    Statement update(state_->db,"UPDATE media_feature_jobs SET completed=? WHERE id=? AND completed=?");
    update.bind(1,static_cast<sqlite3_int64>(progress.completed));update.bind(2,job.id);
    update.bind(3,static_cast<sqlite3_int64>(expected_offset));done(update);
    if(sqlite3_changes(state_->db)!=1)throw std::runtime_error("Feature cursor update failed");
    check_cancelled(stop);transaction.commit();return progress;
}
std::vector<FeatureMatch> FingerprintCache::search_features(const FeatureKey& key,
    std::span<const float> query,std::size_t k,std::stop_token stop) const {
    validate_feature_key(key);
    if(!k||k>4096||query.size()!=key.dimensions)throw std::invalid_argument("Invalid feature search");
    static_cast<void>(encode_feature(key,query));
    check_cancelled(stop);
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN");
    std::priority_queue<FeatureMatch,std::vector<FeatureMatch>,decltype(&better_match)> best(&better_match);
    {
        Statement rows(state_->db,"SELECT content,payload FROM media_features WHERE model=? AND preprocessing=? AND dimensions=?");
        bind_feature_key(rows,1,key);
        while(rows.step()==SQLITE_ROW) {
            check_cancelled(stop);
            auto digest=column_text(rows.value,0);
            require_content_digest(digest);
            auto values=feature_column(rows.value,1,key);
            FeatureMatch match{std::move(digest),cosine_similarity(query,values)};
            if(best.size()<k)best.push(std::move(match));
            else if(better_match(match,best.top())) {best.pop();best.push(std::move(match));}
        }
    }
    check_cancelled(stop);
    transaction.commit();
    std::vector<FeatureMatch> results;
    results.reserve(best.size());
    while(!best.empty()){results.push_back(best.top());best.pop();}
    std::ranges::sort(results,better_match);
    return results;
}
DatabaseUsage FingerprintCache::database_usage() const {
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN");
    DatabaseUsage usage{nonnegative_scalar(state_->db,"PRAGMA page_size"),
        nonnegative_scalar(state_->db,"PRAGMA page_count"),
        nonnegative_scalar(state_->db,"PRAGMA freelist_count"),feature_bytes(state_->db)};
    if(!usage.page_bytes||usage.free_pages>usage.allocated_pages)
        throw std::runtime_error("Invalid database page accounting");
    transaction.commit();
    return usage;
}
CheckpointResult FingerprintCache::checkpoint_database() {
    std::lock_guard guard(state_->lock);
    Statement checkpoint(state_->db,"PRAGMA wal_checkpoint(PASSIVE)");
    if(checkpoint.step()!=SQLITE_ROW)throw std::runtime_error("Missing checkpoint result");
    const auto busy=sqlite3_column_int(checkpoint.value,0);
    const auto log=sqlite3_column_int(checkpoint.value,1);
    const auto written=sqlite3_column_int(checkpoint.value,2);
    if((busy!=0&&busy!=1)||log<0||written<0||written>log||checkpoint.step()!=SQLITE_DONE)
        throw std::runtime_error("Invalid checkpoint result");
    return {busy!=0,log,written};
}
void FingerprintCache::compact_database() {
    std::lock_guard guard(state_->lock);
    require_known_schema(state_->db);
    require_integrity(state_->db);
    execute(state_->db,"VACUUM");
    require_integrity(state_->db);
}

std::uint64_t FingerprintCache::set_database_page_limit(std::uint64_t pages){
    if(!pages||pages>2147483647ull)throw std::invalid_argument("Invalid database page limit");
    std::lock_guard guard(state_->lock);
    const auto current=nonnegative_scalar(state_->db,"PRAGMA page_count");
    if(pages<current)throw std::invalid_argument("Page limit below current allocation");
    const auto sql="PRAGMA max_page_count="+std::to_string(pages);
    const auto actual=nonnegative_scalar(state_->db,sql.c_str());
    if(actual!=pages)throw std::runtime_error("Database page limit not applied");
    return actual;
}

void FingerprintCache::record_diagnostic(const DiagnosticEvent& event,std::size_t retain){
    const auto op=static_cast<int>(event.operation),outcome=static_cast<int>(event.outcome);
    constexpr auto maximum=static_cast<std::uint64_t>((std::numeric_limits<sqlite3_int64>::max)());
    if(op<0||op>1||outcome<0||outcome>3||!retain||retain>4096||
       event.items>maximum||event.elapsed_ms>maximum)
        throw std::invalid_argument("Invalid diagnostic event");
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN IMMEDIATE");
    const auto last=nonnegative_scalar(state_->db,"SELECT coalesce(max(sequence),0) FROM media_diagnostics");
    if(last==maximum)throw std::runtime_error("Diagnostic sequence exhausted");
    const auto seq=last+1;
    Statement insert(state_->db,"INSERT INTO media_diagnostics VALUES(?,?,?,?,?,?)");
    insert.bind(1,static_cast<sqlite3_int64>(seq));
    insert.bind(2,static_cast<sqlite3_int64>(op));
    insert.bind(3,static_cast<sqlite3_int64>(outcome));
    insert.bind(4,static_cast<sqlite3_int64>(event.items));
    insert.bind(5,static_cast<sqlite3_int64>(event.elapsed_ms));
    insert.bind(6,static_cast<sqlite3_int64>(event.native_code));done(insert);
    if(seq>retain){
        Statement prune(state_->db,"DELETE FROM media_diagnostics WHERE sequence<=?");
        prune.bind(1,static_cast<sqlite3_int64>(seq-retain));done(prune);
    }
    transaction.commit();
}
std::vector<DiagnosticRecord> FingerprintCache::recent_diagnostics(std::size_t limit) const{
    if(!limit||limit>4096)throw std::invalid_argument("Invalid diagnostic limit");
    std::lock_guard guard(state_->lock);
    Statement stmt(state_->db,"SELECT sequence,operation,outcome,items,elapsed,native_code FROM media_diagnostics ORDER BY sequence DESC LIMIT ?");
    stmt.bind(1,static_cast<sqlite3_int64>(limit));
    std::vector<DiagnosticRecord> results;
    while(stmt.step()==SQLITE_ROW){
        for(int i=0;i<6;++i)
            if(sqlite3_column_type(stmt.value,i)!=SQLITE_INTEGER)throw std::runtime_error("Invalid diagnostic column");
        const auto seq=sqlite3_column_int64(stmt.value,0),op=sqlite3_column_int64(stmt.value,1),
            outcome=sqlite3_column_int64(stmt.value,2),items=sqlite3_column_int64(stmt.value,3),
            elapsed=sqlite3_column_int64(stmt.value,4),code=sqlite3_column_int64(stmt.value,5);
        if(seq<=0||op<0||op>1||outcome<0||outcome>3||items<0||elapsed<0||
           code<(std::numeric_limits<int>::min)()||code>(std::numeric_limits<int>::max)())
            throw std::runtime_error("Invalid diagnostic record");
        results.push_back({static_cast<std::uint64_t>(seq),
            {static_cast<DiagnosticOperation>(op),static_cast<DiagnosticOutcome>(outcome),
             static_cast<std::uint64_t>(items),static_cast<std::uint64_t>(elapsed),static_cast<int>(code)}});
    }
    return results;
}

namespace {
std::uint64_t external_generation(sqlite3* db){
    Statement row(db,"SELECT generation FROM media_external_state WHERE id=1");
    if(row.step()==SQLITE_DONE)return 0;
    const auto n=sqlite3_column_int64(row.value,0);
    if(n<=0)throw std::runtime_error("Invalid external result generation");
    return static_cast<std::uint64_t>(n);
}
std::string object_key(const FileIdentity& id){
    const auto key=identity_key(id);
    const auto first=key.find(':');
    return key.substr(0,first+33);
}
}
namespace { void validate_settings(const RuntimeSettings& value); }
ExternalDuplicateSummary FingerprintCache::refresh_external_duplicates(
    const fs::path& input,std::stop_token stop,const ExternalHook& hook,
    std::optional<RuntimeSettings> settings_override){
    ExternalDuplicateSummary report;
    try{
        check_cancelled(stop);
        verify_private_workspace(state_->path.parent_path());
        const auto root=checked_absolute_path(input);
        require_real_directory_chain(root);
        require_database_outside(state_->path,root);
        // Do not scan the workspace itself or a subtree of it.
        require_database_outside(root/"unused.sqlite",state_->path.parent_path());
        const auto settings=settings_override?*settings_override:load_settings().value;
        validate_settings(settings);
        const auto configured_workers=settings.workers;
        const auto source_storage=observe_storage_identity(root);
        const auto target_storage=observe_storage_identity(state_->path.parent_path());
        IoScheduler job_io(settings.io_global,settings.io_per_volume);
        const auto register_disks=[&](const StorageObservation& observation){
            if(!observation.topology.complete)return;
            std::vector<std::uint32_t> disks;
            for(const auto& disk:observation.topology.disks)disks.push_back(disk.disk_number);
            job_io.register_volume_disks(observation.volume,disks);
        };
        register_disks(source_storage);
        if(target_storage.volume!=source_storage.volume)register_disks(target_storage);
        const auto verify_storage=[&]{
            verify_storage_identity(root,source_storage);
            verify_storage_identity(state_->path.parent_path(),target_storage);
        };
        require_storage_capacity(discover_storage(state_->path.parent_path()),0,64ull*1024*1024);
        std::lock_guard guard(state_->lock);
        auto* db=state_->db;
        execute(db,"PRAGMA temp_store=FILE");
        execute(db,"PRAGMA cache_size=-8192");
        const auto current_limit=nonnegative_scalar(db,"PRAGMA max_page_count");
        const auto configured_limit=std::min(current_limit,settings.database_pages);
        if(configured_limit<nonnegative_scalar(db,"PRAGMA page_count"))
            throw std::runtime_error("Configured database page budget below current allocation");
        const auto page_limit_sql="PRAGMA max_page_count="+std::to_string(configured_limit);
        if(nonnegative_scalar(db,page_limit_sql.c_str())!=configured_limit)
            throw std::runtime_error("Configured database page budget not applied");
        DatabaseTransaction transaction(db,"BEGIN IMMEDIATE");
        const auto previous=external_generation(db);
        if(previous>=static_cast<std::uint64_t>((std::numeric_limits<sqlite3_int64>::max)()))
            throw std::runtime_error("External generation exhausted");
        execute(db,"DELETE FROM media_external_candidates");
        execute(db,"DELETE FROM media_external_members");
        {
            Statement insert(db,"INSERT INTO media_external_candidates VALUES(?,?,?)");
            struct Candidate { fs::path path; Fingerprint fingerprint; };
            constexpr std::size_t queue_bytes=2*1024*1024;
            BoundedQueue<MediaFile> input_queue(128,queue_bytes);
            BoundedQueue<Candidate> output_queue(128,queue_bytes);
            std::stop_source internal;
            std::stop_callback cancel(stop,[&]{internal.request_stop();});
            const auto token=internal.get_token();
            std::mutex failure_lock;
            std::exception_ptr failure;
            auto fail=[&](std::exception_ptr e){
                {std::lock_guard lock(failure_lock);if(!failure)failure=e;}
                internal.request_stop();
            };
            // One scanner plus a bounded pool of hashing workers. A single
            // reservation prevents nested admission deadlocks.
            auto reservation=shared_worker_budget().acquire_up_to(
                std::min(9u,configured_workers+1));
            if(reservation.count()<2)throw std::runtime_error("External pipeline needs two worker slots");
            const auto hash_workers=reservation.count()-1;
            report.hash_workers=hash_workers;
            std::atomic_uint remaining{hash_workers};
            std::jthread producer;
            std::vector<std::jthread> hashers;
            hashers.reserve(hash_workers);
            try{
                producer=std::jthread([&]{
                    try{
                        const auto scanned=scan_stream(root,[&](const MediaFile& file){
                            if(file.path.native().size()>32767)throw std::runtime_error("Path exceeds queue policy");
                            const auto weight=sizeof(MediaFile)+file.path.native().size()*sizeof(fs::path::value_type);
                            return input_queue.push(file,token,weight);
                        },token);
                        if(scanned.cancelled)throw Cancelled{};
                        if(!scanned.complete())throw std::runtime_error("Incomplete external scan");
                    }catch(...){fail(std::current_exception());}
                    input_queue.close();
                });
                for(unsigned i=0;i<hash_workers;++i){
                    hashers.emplace_back([&]{
                        try{
                            while(auto file=input_queue.pop(token)){
                                const auto observed=[&]{FileReader reader(file->path);return reader.identity();}();
                                const std::array volumes{observed.volume};
                                refresh_shared_io_pressure();
                                auto fp=[&]{
                                    auto local_io=job_io.acquire(volumes,token);
                                    auto io=shared_io_scheduler().acquire(volumes,token);
                                    auto lease=shared_buffer_budget().acquire(file_read_block_bytes,token);
                                    return fingerprint(file->path,token);
                                }();
                                if(fp.identity!=observed||fp.identity.size!=file->size)
                                    throw std::runtime_error("File changed during external scan");
                                const auto weight=sizeof(Candidate)+file->path.native().size()*sizeof(fs::path::value_type)+fp.sha256.size();
                                if(!output_queue.push({std::move(file->path),std::move(fp)},token,weight))
                                    throw std::runtime_error("External result queue closed early");
                            }
                        }catch(...){fail(std::current_exception());}
                        if(remaining.fetch_sub(1)==1)output_queue.close();
                    });
                }
                while(auto candidate=output_queue.pop(token)){
                    insert.bind(1,candidate->fingerprint.sha256);
                    insert.bind(2,utf8(candidate->path));insert.bind(3,identity_key(candidate->fingerprint.identity));
                    done(insert);insert.reset();
                    ++report.files;
                    if(hook)hook(ExternalCheckpoint::candidate_staged,report.files);
                    if(report.files%1024==0){
                        verify_storage();
                        require_storage_capacity(discover_storage(state_->path.parent_path()),0,64ull*1024*1024);
                    }
                }
            }catch(...){fail(std::current_exception());}
            if(producer.joinable())producer.join();
            for(auto& worker:hashers)worker.join();
            if(failure)std::rethrow_exception(failure);
            check_cancelled(stop);
            report.queued_input_bytes=input_queue.peak_bytes();
            report.queued_result_bytes=output_queue.peak_bytes();

        }
        {
            Statement rows(db,"SELECT digest,path,identity FROM media_external_candidates ORDER BY digest,path");
            Statement member(db,"INSERT OR IGNORE INTO media_external_members VALUES(?,?,?,?)");
            Statement remove(db,"DELETE FROM media_external_members WHERE digest=?");
            std::string digest;
            fs::path representative;
            FileIdentity representative_id;
            std::uint64_t count{};
            const auto finish=[&]{
                if(!count)return;
                if(count==1){remove.bind(1,digest);done(remove);remove.reset();}
                else{++report.groups;report.members+=count;}
                count=0;
            };
            while(rows.step()==SQLITE_ROW){
                check_cancelled(stop);
                const auto current=column_text(rows.value,0),name=column_text(rows.value,1),key=column_text(rows.value,2);
                if(!digest_valid(current))throw std::runtime_error("Invalid candidate digest");
                const auto path=from_utf8(name);
                FileReader reader(path);
                const auto id=reader.identity();
                if(identity_key(id)!=key)throw std::runtime_error("Candidate identity changed");
                if(current!=digest){
                    finish();digest=current;representative=path;representative_id=id;
                }else if(!id.same_object(representative_id)){
                    const std::array volumes{representative_id.volume,id.volume};
                    auto local_io=job_io.acquire(volumes,stop);
                    auto shared_io=shared_io_scheduler().acquire(volumes,stop);
                    auto lease=shared_buffer_budget().acquire(2*file_read_block_bytes,stop);
                    if(!equal_contents(representative,representative_id,path,id,stop))
                        throw std::runtime_error("Digest collision or inconsistent candidate; no results published");
                }
                member.bind(1,current);member.bind(2,object_key(id));member.bind(3,name);member.bind(4,key);
                done(member);
                if(sqlite3_changes(db)==1)++count;else ++report.aliases;
                member.reset();
                if(hook)hook(ExternalCheckpoint::member_verified,report.groups);
            }
            finish();
        }
        if(hook)hook(ExternalCheckpoint::before_commit,report.members);
        // Compare a second complete namespace traversal against the staged
        // candidate set. The transient index is created and removed inside
        // this transaction; it is never part of the committed cache schema.
        // Consuming each row also detects repeated observations.
        execute(db,"CREATE UNIQUE INDEX media_external_recheck_path ON media_external_candidates(path)");
        {
            Statement consume(db,"DELETE FROM media_external_candidates WHERE path=? AND identity=?");
            std::uint64_t observed{};
            const auto checked=scan_stream(root,[&](const MediaFile& file){
                check_cancelled(stop);
                FileReader reader(file.path);
                const auto id=reader.identity();
                if(id.size!=file.size)throw std::runtime_error("File changed during final namespace traversal");
                consume.bind(1,utf8(file.path));consume.bind(2,identity_key(id));
                done(consume);
                if(sqlite3_changes(db)!=1)throw std::runtime_error("New, repeated or changed path before publication");
                consume.reset();
                ++observed;
                return true;
            },stop);
            if(checked.cancelled)throw Cancelled{};
            if(!checked.complete()||observed!=report.files||
               nonnegative_scalar(db,"SELECT count(*) FROM media_external_candidates")!=0)
                throw std::runtime_error("Media namespace changed before publication");
        }
        execute(db,"DROP INDEX media_external_recheck_path");
        Statement state(db,"INSERT OR REPLACE INTO media_external_state VALUES(1,?,?)");
        state.bind(1,static_cast<sqlite3_int64>(previous+1));state.bind(2,utf8(root));done(state);
        verify_storage();
        require_storage_capacity(discover_storage(state_->path.parent_path()),0,64ull*1024*1024);
        check_cancelled(stop);transaction.commit();
        report.generation=previous+1;report.published=true;
    }catch(const Cancelled&){report.cancelled=true;}
    catch(const std::exception& e){report.issues.push_back({input,e.what()});}
    if(!report.published)report.files=report.groups=report.members=report.aliases=0;
    return report;
}
ExternalPage FingerprintCache::external_duplicates_page(const ExternalCursor& cursor,std::size_t limit) const{
    if(!cursor.generation||!limit||limit>4096||
       (cursor.digest.empty()!=cursor.object.empty())||
       (!cursor.digest.empty()&&!digest_valid(cursor.digest))||cursor.object.size()>64)
        throw std::invalid_argument("Invalid external result cursor");
    std::lock_guard guard(state_->lock);
    auto* db=state_->db;
    DatabaseTransaction transaction(db,"BEGIN");
    if(external_generation(db)!=cursor.generation)throw std::runtime_error("Stale external result cursor");
    ExternalPage result;result.next=cursor;
    Statement rows(db,"SELECT digest,object,path,identity FROM media_external_members "
        "WHERE (digest,object)>(?,?) ORDER BY digest,object LIMIT ?");
    rows.bind(1,cursor.digest);rows.bind(2,cursor.object);
    rows.bind(3,static_cast<sqlite3_int64>(limit+1));
    while(rows.step()==SQLITE_ROW){
        if(result.members.size()==limit){result.has_more=true;break;}
        auto digest=column_text(rows.value,0),object=column_text(rows.value,1);
        if(!digest_valid(digest)||object.empty()||object.size()>64)
            throw std::runtime_error("Invalid external result");
        result.next={cursor.generation,digest,object};
        result.members.push_back({from_utf8(column_text(rows.value,2)),std::move(digest),
            std::move(object),column_text(rows.value,3)});
    }
    transaction.commit();return result;
}

namespace {
void validate_settings(const RuntimeSettings& value){
    if(!value.workers||value.workers>64||!value.io_global||value.io_global>64||
       !value.io_per_volume||value.io_per_volume>value.io_global||
       value.database_pages<256||value.database_pages>2147483647ull)
        throw std::invalid_argument("Invalid runtime configuration");
}
SettingsSnapshot read_settings(sqlite3* db){
    Statement row(db,"SELECT generation,workers,io_global,io_volume,database_pages FROM media_settings WHERE id=1");
    if(row.step()==SQLITE_DONE)return {};
    for(int i=0;i<5;++i)
        if(sqlite3_column_type(row.value,i)!=SQLITE_INTEGER)throw std::runtime_error("Invalid configuration type");
    const auto generation=sqlite3_column_int64(row.value,0);
    const auto workers=sqlite3_column_int64(row.value,1),global=sqlite3_column_int64(row.value,2),
        volume=sqlite3_column_int64(row.value,3),pages=sqlite3_column_int64(row.value,4);
    if(generation<=0||workers<1||workers>64||global<1||global>64||
       volume<1||volume>global||pages<256||pages>2147483647)
        throw std::runtime_error("Stored configuration violates policy");
    return {static_cast<std::uint64_t>(generation),{static_cast<unsigned>(workers),
        static_cast<unsigned>(global),static_cast<unsigned>(volume),static_cast<std::uint64_t>(pages)}};
}
}
SettingsSnapshot FingerprintCache::load_settings() const{
    std::lock_guard guard(state_->lock);
    return read_settings(state_->db);
}
SettingsSnapshot FingerprintCache::save_settings(const RuntimeSettings& value,std::uint64_t expected){
    validate_settings(value);
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN IMMEDIATE");
    const auto current=read_settings(state_->db);
    if(current.generation!=expected||expected>=static_cast<std::uint64_t>((std::numeric_limits<sqlite3_int64>::max)()))
        throw std::runtime_error("Stale or exhausted configuration generation");
    Statement row(state_->db,"INSERT OR REPLACE INTO media_settings VALUES(1,?,?,?,?,?)");
    row.bind(1,static_cast<sqlite3_int64>(expected+1));row.bind(2,static_cast<sqlite3_int64>(value.workers));
    row.bind(3,static_cast<sqlite3_int64>(value.io_global));row.bind(4,static_cast<sqlite3_int64>(value.io_per_volume));
    row.bind(5,static_cast<sqlite3_int64>(value.database_pages));done(row);
    transaction.commit();return {expected+1,value};
}


namespace {
constexpr int graph_application_id=1296649813;
constexpr std::size_t graph_degree=32,graph_links=16;
constexpr const char* graph_meta_sql="CREATE TABLE graph_meta(id INTEGER PRIMARY KEY CHECK(id=1),model TEXT NOT NULL,preprocessing TEXT NOT NULL,dimensions INTEGER NOT NULL) WITHOUT ROWID";
constexpr const char* graph_nodes_sql="CREATE TABLE graph_nodes(id TEXT PRIMARY KEY,payload BLOB NOT NULL) WITHOUT ROWID";
constexpr const char* graph_edges_sql="CREATE TABLE graph_edges(source TEXT NOT NULL REFERENCES graph_nodes(id) ON DELETE CASCADE,target TEXT NOT NULL REFERENCES graph_nodes(id) ON DELETE CASCADE,PRIMARY KEY(source,target),CHECK(source<>target)) WITHOUT ROWID";
constexpr const char* graph_target_sql="CREATE INDEX graph_target ON graph_edges(target)";
void graph_schema(sqlite3* db){
    const std::map<std::string,std::string> expected{
        {"graph_meta",graph_meta_sql},{"graph_nodes",graph_nodes_sql},
        {"graph_edges",graph_edges_sql},{"graph_target",graph_target_sql}};
    Statement rows(db,"SELECT name,sql FROM sqlite_master ORDER BY name");
    std::size_t count{};
    while(rows.step()==SQLITE_ROW){
        const auto it=expected.find(column_text(rows.value,0));
        if(it==expected.end()||normalized_schema(column_text(rows.value,1))!=normalized_schema(it->second))
            throw std::runtime_error("Unexpected persisted graph schema");
        ++count;
    }
    if(count!=expected.size())throw std::runtime_error("Incomplete persisted graph schema");
}
std::optional<std::vector<float>> graph_node(sqlite3* db,const FeatureKey& key,const std::string& id){
    require_content_digest(id);
    Statement row(db,"SELECT payload FROM graph_nodes WHERE id=?");
    row.bind(1,id);
    if(row.step()!=SQLITE_ROW)return {};
    return feature_column(row.value,0,key);
}
std::vector<std::string> graph_neighbors(sqlite3* db,const std::string& id){
    Statement rows(db,"SELECT target FROM graph_edges WHERE source=? ORDER BY target LIMIT 33");
    rows.bind(1,id);
    std::vector<std::string> result;
    while(rows.step()==SQLITE_ROW){
        auto target=column_text(rows.value,0);require_content_digest(target);
        if(target==id||result.size()==graph_degree)throw std::runtime_error("Invalid persisted graph degree");
        result.push_back(std::move(target));
    }
    return result;
}
void graph_set_neighbors(sqlite3* db,const std::string& id,std::span<const std::string> neighbors){
    if(neighbors.size()>graph_degree)throw std::runtime_error("Persisted graph degree exceeded");
    Statement remove(db,"DELETE FROM graph_edges WHERE source=?");
    remove.bind(1,id);done(remove);
    Statement insert(db,"INSERT INTO graph_edges VALUES(?,?)");
    for(const auto& target:neighbors){
        insert.bind(1,id);insert.bind(2,target);done(insert);insert.reset();
    }
}
std::vector<FeatureMatch> graph_query(sqlite3* db,const FeatureKey& key,std::span<const float> query,
    std::size_t k,std::size_t exploration,std::stop_token stop){
    if(!k||k>128||exploration<k||exploration>1024||query.size()!=key.dimensions)
        throw std::invalid_argument("Invalid persisted graph search budget");
    static_cast<void>(encode_feature(key,query));
    std::set<std::string> visited;
    std::set<FeatureMatch,decltype(&better_match)> frontier(&better_match);
    std::vector<FeatureMatch> results;
    const auto visit=[&](std::string id){
        check_cancelled(stop);
        if(!visited.insert(id).second)return;
        auto values=graph_node(db,key,id);
        if(!values)throw std::runtime_error("Persisted graph edge lacks node");
        FeatureMatch hit{std::move(id),cosine_similarity(query,*values)};
        frontier.insert(hit);results.push_back(std::move(hit));
    };
    // Deterministic diverse entry points from both lexical ends.
    for(const auto* sql:{"SELECT id FROM graph_nodes ORDER BY id LIMIT 8",
                         "SELECT id FROM graph_nodes ORDER BY id DESC LIMIT 8"}){
        Statement seeds(db,sql);
        while(seeds.step()==SQLITE_ROW)visit(column_text(seeds.value,0));
    }
    for(std::size_t i=0;i<exploration&&!frontier.empty();++i){
        check_cancelled(stop);
        const auto id=frontier.begin()->content_sha256;frontier.erase(frontier.begin());
        for(auto neighbor:graph_neighbors(db,id))visit(std::move(neighbor));
    }
    std::sort(results.begin(),results.end(),better_match);
    if(results.size()>k)results.resize(k);
    return results;
}
bool graph_insert(sqlite3* db,const FeatureKey& key,const FeatureRecord& record,std::stop_token stop){
    check_cancelled(stop);require_content_digest(record.content_sha256);
    const auto payload=encode_feature(key,record.values);
    if(const auto old=graph_node(db,key,record.content_sha256)){
        if(encode_feature(key,*old)!=payload)throw std::runtime_error("Persisted graph content identity reused with different vector");
        return false;
    }
    const auto nearest_matches=graph_query(db,key,record.values,graph_links,64,stop);
    Statement insert(db,"INSERT INTO graph_nodes VALUES(?,?)");
    insert.bind(1,record.content_sha256);insert.bind_blob(2,payload);done(insert);
    std::vector<std::string> links;
    for(const auto& hit:nearest_matches)links.push_back(hit.content_sha256);
    graph_set_neighbors(db,record.content_sha256,links);
    for(const auto& id:links){
        check_cancelled(stop);
        auto neighbors=graph_neighbors(db,id);neighbors.push_back(record.content_sha256);
        if(neighbors.size()>graph_degree){
            const auto center=graph_node(db,key,id);
            if(!center)throw std::runtime_error("Missing graph center");
            std::vector<FeatureMatch> scores;
            for(const auto& target:neighbors){
                const auto v=graph_node(db,key,target);
                if(!v)throw std::runtime_error("Missing graph neighbor");
                scores.push_back({target,cosine_similarity(*center,*v)});
            }
            std::sort(scores.begin(),scores.end(),better_match);
            neighbors.clear();
            for(std::size_t i=0;i<graph_degree;++i)neighbors.push_back(scores[i].content_sha256);
        }
        graph_set_neighbors(db,id,neighbors);
    }
    return true;
}
bool graph_erase(sqlite3* db,const std::string& id){
    require_content_digest(id);
    Statement row(db,"DELETE FROM graph_nodes WHERE id=?");
    row.bind(1,id);done(row);
    return sqlite3_changes(db)==1;
}
void verify_graph_header(const fs::path& path){
    FileReader reader(path);
    const auto identity=reader.identity();
    std::array<std::byte,100> header{};
    std::size_t at{};
    while(at<header.size()){
        const auto n=reader.read(std::span(header).subspan(at));
        if(!n)throw std::runtime_error("Truncated graph database header");
        at+=n;
    }
    constexpr char magic[]="SQLite format 3";
    std::uint32_t id{},version{};
    for(unsigned i=0;i<4;++i){
        id=(id<<8)|std::to_integer<std::uint32_t>(header[68+i]);
        version=(version<<8)|std::to_integer<std::uint32_t>(header[60+i]);
    }
    if(std::memcmp(header.data(),magic,sizeof(magic))!=0||id!=static_cast<std::uint32_t>(graph_application_id)||
       version!=1||reader.identity()!=identity)throw std::runtime_error("Unrecognized graph database header");
}
}
struct PersistentGraphIndex::State {
    sqlite3* db{};
    FeatureKey key;
    std::mutex lock;
    ~State(){if(db)sqlite3_close(db);}
};
PersistentGraphIndex::PersistentGraphIndex(const fs::path& input,const FeatureKey& key,std::uint64_t page_limit):state_(std::make_unique<State>()){
    if(page_limit<256||page_limit>2147483647ull)throw std::invalid_argument("Invalid graph page budget");
    validate_feature_key(key);
    if(key.dimensions>4096)throw std::invalid_argument("Persisted graph dimensions");
    state_->key=key;
    const auto path=checked_absolute_path(input);
    if(path.extension()!=".sqlite")throw std::invalid_argument("Graph database extension");
    require_real_directory_chain(path.parent_path());verify_private_workspace(path.parent_path());
    const bool exists=existing_regular(path);
    if(exists)verify_graph_header(path);
    for(const auto* suffix:{"-wal","-shm","-journal"}){
        auto sidecar=path;sidecar+=suffix;
        if(existing_regular(sidecar)&&!exists)throw std::runtime_error("Unexpected graph sidecar");
    }
    const auto filename=database_filename(path);
    const auto result=sqlite3_open_v2(filename.name.c_str(),&state_->db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX|
        (exists?0:SQLITE_OPEN_CREATE),filename.vfs);
    if(result!=SQLITE_OK)throw DatabaseError(result,std::string("Open graph database: ")+
        (state_->db?sqlite3_errmsg(state_->db):"no database handle"));
    auto* db=state_->db;
    check(db,sqlite3_busy_timeout(db,5000),"Set graph timeout");
    execute(db,"PRAGMA trusted_schema=OFF");
    if(exists){
        if(scalar_int(db,"PRAGMA application_id")!=graph_application_id||scalar_int(db,"PRAGMA user_version")!=1)
            throw std::runtime_error("Unrecognized graph database");
        graph_schema(db);
    }else{
        DatabaseTransaction transaction(db,"BEGIN IMMEDIATE");
        if(scalar_int(db,"PRAGMA application_id")!=0||scalar_int(db,"SELECT count(*) FROM sqlite_master")!=0)
            throw std::runtime_error("Graph creation namespace changed");
        execute(db,graph_meta_sql);execute(db,graph_nodes_sql);execute(db,graph_edges_sql);execute(db,graph_target_sql);
        Statement meta(db,"INSERT INTO graph_meta VALUES(1,?,?,?)");
        meta.bind(1,key.model_sha256);meta.bind(2,key.preprocessing);meta.bind(3,static_cast<sqlite3_int64>(key.dimensions));done(meta);
        execute(db,"PRAGMA application_id=1296649813");execute(db,"PRAGMA user_version=1");
        transaction.commit();
    }
    {
        Statement row(db,"SELECT model,preprocessing,dimensions FROM graph_meta WHERE id=1");
        if(row.step()!=SQLITE_ROW||column_text(row.value,0)!=key.model_sha256||
           column_text(row.value,1)!=key.preprocessing||sqlite3_column_int64(row.value,2)!=static_cast<sqlite3_int64>(key.dimensions)||
           row.step()!=SQLITE_DONE)throw std::runtime_error("Persisted graph compatibility mismatch");
    }
    require_integrity(db);
    execute(db,"PRAGMA foreign_keys=ON");
    {Statement foreign(db,"PRAGMA foreign_key_check");if(foreign.step()!=SQLITE_DONE)throw std::runtime_error("Invalid graph references");}
    {Statement mode(db,"PRAGMA journal_mode=WAL");if(mode.step()!=SQLITE_ROW||column_text(mode.value,0)!="wal")throw std::runtime_error("Graph WAL unavailable");}
    execute(db,"PRAGMA synchronous=FULL");
    if(nonnegative_scalar(db,"PRAGMA page_count")>page_limit)throw std::runtime_error("Graph exceeds page budget");
    const auto page_sql="PRAGMA max_page_count="+std::to_string(page_limit);
    if(nonnegative_scalar(db,page_sql.c_str())!=page_limit)throw std::runtime_error("Graph page budget rejected");
    execute(db,"PRAGMA temp_store=FILE");
}
PersistentGraphIndex::~PersistentGraphIndex()=default;
std::uint64_t PersistentGraphIndex::size() const{
    std::lock_guard guard(state_->lock);
    return nonnegative_scalar(state_->db,"SELECT count(*) FROM graph_nodes");
}
std::uint64_t PersistentGraphIndex::data_version() const{
    std::lock_guard guard(state_->lock);
    return nonnegative_scalar(state_->db,"PRAGMA data_version");
}
bool PersistentGraphIndex::insert(const FeatureRecord& record,std::stop_token stop){
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN IMMEDIATE");
    if(nonnegative_scalar(state_->db,"SELECT count(*) FROM graph_nodes")>=1000000&&
       !graph_node(state_->db,state_->key,record.content_sha256))throw std::runtime_error("Persisted graph node budget");
    const auto inserted=graph_insert(state_->db,state_->key,record,stop);
    check_cancelled(stop);transaction.commit();return inserted;
}
bool PersistentGraphIndex::erase(const std::string& digest,std::stop_token stop){
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN IMMEDIATE");
    check_cancelled(stop);
    const auto erased=graph_erase(state_->db,digest);
    check_cancelled(stop);transaction.commit();return erased;
}
PersistentGraphUpdate PersistentGraphIndex::synchronize(std::span<const FeatureRecord> records,std::stop_token stop){
    if(records.size()>20000)throw std::invalid_argument("Graph snapshot budget");
    std::set<std::string> wanted;
    for(const auto& r:records){
        check_cancelled(stop);require_content_digest(r.content_sha256);
        if(!wanted.insert(r.content_sha256).second)throw std::invalid_argument("Repeated graph member");
        static_cast<void>(encode_feature(state_->key,r.values));
    }
    std::lock_guard guard(state_->lock);
    auto* db=state_->db;
    DatabaseTransaction transaction(db,"BEGIN IMMEDIATE");
    if(nonnegative_scalar(db,"SELECT count(*) FROM graph_nodes")>20000)throw std::runtime_error("Graph snapshot exceeds synchronization policy");
    PersistentGraphUpdate result;
    std::vector<std::string> removed;
    {
        Statement rows(db,"SELECT id FROM graph_nodes ORDER BY id");
        while(rows.step()==SQLITE_ROW){
            check_cancelled(stop);auto id=column_text(rows.value,0);
            if(!wanted.contains(id))removed.push_back(std::move(id));
        }
    }
    for(const auto& id:removed){check_cancelled(stop);if(graph_erase(db,id))++result.removed;}
    for(const auto& r:records){
        if(graph_insert(db,state_->key,r,stop))++result.inserted;else ++result.retained;
    }
    check_cancelled(stop);transaction.commit();return result;
}
PersistentGraphUpdate PersistentGraphIndex::synchronize_stream(const std::function<void(const Emitter&)>& producer,std::stop_token stop){
    if(!producer)throw std::invalid_argument("Missing graph producer");
    std::lock_guard guard(state_->lock);
    auto* db=state_->db;
    DatabaseTransaction transaction(db,"BEGIN IMMEDIATE");
    execute(db,"CREATE TEMP TABLE graph_wanted(id TEXT PRIMARY KEY) WITHOUT ROWID");
    PersistentGraphUpdate result;
    std::size_t count{};
    {
    Statement wanted(db,"INSERT INTO graph_wanted VALUES(?)");
    const Emitter emit=[&](const std::string& id,const Supplier& supplier){
        check_cancelled(stop);
        if(++count>1000000)throw std::runtime_error("Graph streaming membership budget");
        require_content_digest(id);
        wanted.bind(1,id);done(wanted);wanted.reset();
        if(graph_node(db,state_->key,id)){++result.retained;return;}
        if(!supplier)throw std::invalid_argument("Missing graph feature supplier");
        auto values=supplier();
        if(!graph_insert(db,state_->key,{id,std::move(values)},stop))throw std::runtime_error("Graph changed within transaction");
        ++result.inserted;
    };
    producer(emit);
    }
    check_cancelled(stop);
    execute(db,"DELETE FROM graph_nodes WHERE id NOT IN (SELECT id FROM graph_wanted)");
    result.removed=static_cast<std::size_t>(sqlite3_changes(db));
    execute(db,"DROP TABLE graph_wanted");
    check_cancelled(stop);transaction.commit();return result;
}
std::optional<std::vector<float>> PersistentGraphIndex::load(const std::string& digest) const{
    std::lock_guard guard(state_->lock);
    return graph_node(state_->db,state_->key,digest);
}
std::vector<FeatureMatch> PersistentGraphIndex::search(std::span<const float> query,
    std::size_t k,std::size_t exploration,std::stop_token stop) const{
    std::lock_guard guard(state_->lock);
    DatabaseTransaction transaction(state_->db,"BEGIN");
    auto result=graph_query(state_->db,state_->key,query,k,exploration,stop);
    check_cancelled(stop);transaction.commit();return result;
}
}
