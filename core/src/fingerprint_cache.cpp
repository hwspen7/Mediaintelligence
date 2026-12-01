#include "media/fingerprint_cache.hpp"
#include "media/path_policy.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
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
    const auto status = fs::symlink_status(path, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        throw std::system_error(ec, "Inspect database path");
    if (status.type() == fs::file_type::not_found || ec == std::errc::no_such_file_or_directory)
        return false;
    if (!fs::is_regular_file(status) || fs::is_symlink(status))
        throw std::runtime_error("Database path is not an ordinary file");
#ifdef _WIN32
    const auto attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Database path is a reparse point or inaccessible");
#endif
    return true;
}
void require_owned_header(const fs::path& path) {
    FileReader reader(path);
    const auto initial = reader.identity();
    std::array<std::byte, 100> header{};
    std::size_t total = 0;
    while (total < header.size()) {
        const auto count = reader.read(std::span(header).subspan(total));
        if (!count) throw std::runtime_error("Unrecognized database header");
        total += count;
    }
    constexpr char magic[] = "SQLite format 3";
    if (std::memcmp(header.data(), magic, sizeof(magic)) != 0)
        throw std::runtime_error("Unrecognized database format");
    const auto read_u32 = [&](std::size_t offset) {
        std::uint32_t result = 0;
        for (std::size_t i = 0; i < 4; ++i)
            result = (result << 8) | std::to_integer<std::uint32_t>(header[offset + i]);
        return result;
    };
    if (read_u32(68) != static_cast<std::uint32_t>(application_id) ||
        read_u32(60) != 1u || reader.identity() != initial)
        throw std::runtime_error("Unrecognized cache database header");
}

void check(sqlite3* db, int result, const char* operation) {
    if (result != SQLITE_OK)
        throw std::runtime_error(std::string(operation) + ": " + sqlite3_errmsg(db));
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
void check_cancelled(std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
}
}

struct FingerprintCache::State {
    sqlite3* db{};
    std::mutex lock;
    ~State() { if (db) sqlite3_close(db); }
};

FingerprintCache::FingerprintCache(const fs::path& input) : state_(std::make_unique<State>()) {
    const auto database = checked_absolute_path(input);
    require_real_directory_chain(database.parent_path());
    if (database.extension() != ".sqlite")
        throw std::runtime_error("Cache database must have the .sqlite extension");
    const bool exists = existing_regular(database);
    if (exists) require_owned_header(database);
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
    const auto filename = utf8(database);
    const auto status = sqlite3_open_v2(filename.c_str(), &state_->db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX | (exists ? 0 : SQLITE_OPEN_CREATE), nullptr);
    if (status != SQLITE_OK)
        throw std::runtime_error(state_->db ? sqlite3_errmsg(state_->db) : "Open cache failed");
    auto* db = state_->db;
    check(db, sqlite3_busy_timeout(db, 5000), "Set database timeout");
    execute(db, "PRAGMA trusted_schema=OFF");
    const auto actual_id = scalar_int(db, "PRAGMA application_id");
    if (exists) {
        if (actual_id != application_id || scalar_int(db, "PRAGMA user_version") != 1)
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
    {
        Statement mode(db, "PRAGMA journal_mode=WAL");
        if (mode.step() != SQLITE_ROW || column_text(mode.value, 0) != "wal")
            throw std::runtime_error("Cache WAL unavailable");
    }
    execute(db, "PRAGMA synchronous=FULL");
    Statement validate(db, "SELECT path, identity, digest FROM fingerprints LIMIT 0");
    static_cast<void>(validate.step());
}
FingerprintCache::~FingerprintCache() = default;

CachedFingerprint FingerprintCache::get(const fs::path& input, std::stop_token stop) {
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
    if (cached) {
        FileReader current(path);
        if (reader.identity() != initial || current.identity() != initial)
            throw std::runtime_error("File changed during cache lookup");
        return {{initial, std::move(*cached)}, true};
    }
    auto result = fingerprint(path, stop);
    if (result.identity != initial || reader.identity() != initial)
        throw std::runtime_error("File changed during cache population");
    check_cancelled(stop);
    {
        std::lock_guard guard(state_->lock);
        Statement stmt(state_->db, "INSERT OR REPLACE INTO fingerprints(path,identity,digest) VALUES(?,?,?)");
        stmt.bind(1, name);
        stmt.bind(2, key);
        stmt.bind(3, result.sha256);
        if (stmt.step() != SQLITE_DONE) throw std::runtime_error("Cache write did not complete");
    }
    return {std::move(result), false};
}
}
