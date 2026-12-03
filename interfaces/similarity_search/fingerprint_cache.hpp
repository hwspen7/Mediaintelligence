#pragma once
#include "storage_engine/file_reader.hpp"
#include "similarity_search/feature_vector.hpp"
#include <optional>
#include <stdexcept>
#include "storage_engine/inventory.hpp"

namespace media {
struct IndexedMedia {
    MediaFile file;
    std::string identity_key;
};
struct MediaSnapshot {
    bool exists{};
    std::uint64_t generation{};
    std::vector<IndexedMedia> files;
};
struct InventoryCursor {
    std::filesystem::path root;
    std::uint64_t generation{};
    std::string after_path;
};
struct InventoryPage {
    bool exists{}, has_more{};
    InventoryCursor next;
    std::vector<IndexedMedia> files;
};
using IndexProgress = std::function<void(const MediaFile&)>;
struct IndexRefresh {
    bool published{};
    bool cancelled{};
    std::uint64_t generation{};
    std::size_t added{}, changed{}, unchanged{}, removed{}, skipped_links{};
    std::vector<ScanIssue> issues;
};

enum class ExternalCheckpoint { candidate_staged, member_verified, before_commit };
using ExternalHook=std::function<void(ExternalCheckpoint,std::uint64_t)>;
struct ExternalDuplicateSummary {
    bool published{},cancelled{};
    std::uint64_t generation{},files{},groups{},members{},aliases{};
    unsigned hash_workers{};
    std::size_t queued_input_bytes{},queued_result_bytes{};
    std::vector<ScanIssue> issues;
};
struct ExternalCursor {
    std::uint64_t generation{};
    std::string digest,object;
};
struct ExternalMember {
    std::filesystem::path path;
    std::string digest,object,identity;
};
struct ExternalPage {
    ExternalCursor next;
    bool has_more{};
    std::vector<ExternalMember> members;
};
struct RuntimeSettings {
    unsigned workers=8,io_global=8,io_per_volume=2;
    std::uint64_t database_pages=262144;
    bool operator==(const RuntimeSettings&) const = default;
};
struct SettingsSnapshot {
    std::uint64_t generation{};
    RuntimeSettings value;
};
struct FeatureRecord {
    std::string content_sha256;
    std::vector<float> values;
};
struct FeatureJob {
    std::string id;
    FeatureKey key;
    // Ordered unique content digests; supplied by trusted caller.
    std::vector<std::string> inputs;
};
struct FeatureJobProgress {
    std::size_t completed{},total{};
    [[nodiscard]] bool finished() const noexcept{return completed==total;}
};
struct FeatureMatch {
    std::string content_sha256;
    double similarity{};
};
class DatabaseError : public std::runtime_error {
    int code_;
public:
    DatabaseError(int code,const std::string& message):std::runtime_error(message),code_(code){}
    [[nodiscard]] int code() const noexcept{return code_;}
    [[nodiscard]] bool storage_full() const noexcept{return (code_&255)==13;}
};
struct DatabaseUsage {
    std::uint64_t page_bytes{}, allocated_pages{}, free_pages{};
    std::uint64_t feature_payload_bytes{};
};
struct CheckpointResult {
    bool busy{};
    int log_frames{}, checkpointed_frames{};
};

enum class DiagnosticOperation { inventory, rebuild };
enum class DiagnosticOutcome { started, succeeded, failed, cancelled };
struct DiagnosticEvent {
    DiagnosticOperation operation{};
    DiagnosticOutcome outcome{};
    std::uint64_t items{}, elapsed_ms{};
    int native_code{};
};
struct DiagnosticRecord {
    std::uint64_t sequence{};
    DiagnosticEvent event;
};

enum class CacheReadPolicy { hint_only, verify_digest };
struct CachedFingerprint {
    Fingerprint fingerprint;
    bool hit{};
    bool rehashed{};
};

// App-owned local database only. A cache hit is a candidate-generation hint,
// never authorization to mutate a file. The caller must still verify equality.
enum class DatabaseOpenPolicy { exclusive_preflight, trusted_shared };
class FingerprintCache {
public:
    explicit FingerprintCache(const std::filesystem::path& database,
        DatabaseOpenPolicy policy=DatabaseOpenPolicy::exclusive_preflight);
    ~FingerprintCache();
    FingerprintCache(const FingerprintCache&) = delete;
    FingerprintCache& operator=(const FingerprintCache&) = delete;
    [[nodiscard]] CachedFingerprint get(const std::filesystem::path& path,
                                        std::stop_token stop = {},
                                        CacheReadPolicy policy = CacheReadPolicy::hint_only);
    // A successful refresh atomically publishes one complete root snapshot.
    // Incomplete and cancelled scans leave the previous snapshot unchanged.
    // The database must be outside the indexed root. The optional synchronous
    // progress callback runs after a row is staged, inside the transaction.
    // It must not reenter this cache; an exception aborts the refresh.
    [[nodiscard]] IndexRefresh refresh_inventory(const std::filesystem::path& root,
                                                  std::stop_token stop = {}, const IndexProgress& progress = {});
    // Historical observations only; never use these records to authorize mutation.
    [[nodiscard]] MediaSnapshot inventory_snapshot(const std::filesystem::path& root) const;
    // Keyset pagination. First request has generation zero and empty after_path.
    // Subsequent requests must reuse the returned cursor. Refresh invalidates
    // older cursors instead of silently mixing records from different generations.
    [[nodiscard]] InventoryPage inventory_page(const InventoryCursor& cursor,
                                                std::size_t limit = 256) const;
    // Content-addressed derived data. A caller must supply a verified primary
    // stream digest and exact model/preprocessing key. Not mutation evidence.
    void store_feature(const std::string& content_sha256, const FeatureKey& key,
                       std::span<const float> values);
    [[nodiscard]] std::optional<std::vector<float>> load_feature(
        const std::string& content_sha256, const FeatureKey& key) const;
    // Explicit maintenance of reconstructible feature data only.
    [[nodiscard]] std::size_t prune_features(const FeatureKey& key, std::size_t limit);
    void verify_database() const;
    // Atomic bounded batch. The quota applies to logical feature payload bytes
    // across all keys, not SQLite pages, WAL or other database data.
    void store_features(const FeatureKey& key, std::span<const FeatureRecord> records,
                        std::uint64_t payload_quota, std::stop_token stop = {});
    // Exact streaming top-k reference search. Memory is O(k + dimensions);
    // no approximate index and no partial results on cancellation/corruption.
    [[nodiscard]] std::vector<FeatureMatch> search_features(const FeatureKey& key,
        std::span<const float> query, std::size_t k, std::stop_token stop = {}) const;
    // Durable checkpoint for reconstructible, content-addressed feature work.
    // No filesystem mutation or claim of real model execution. Each batch and
    // its cursor advance commit atomically. Reopen validates the entire prefix.
    void create_feature_job(const FeatureJob& job,std::stop_token stop={});
    [[nodiscard]] FeatureJobProgress resume_feature_job(const FeatureJob& job,
        std::stop_token stop={}) const;
    [[nodiscard]] FeatureJobProgress commit_feature_job_chunk(const FeatureJob& job,
        std::size_t expected_offset,std::span<const FeatureRecord> records,
        std::uint64_t payload_quota,std::stop_token stop={});
    // Disk-backed exact duplicate scan, no full inventory or group in RAM.
    // All result rows publish atomically; a failure retains the prior generation.
    // Private workspace database only. Primary-stream equality, not mutation authority.
    [[nodiscard]] ExternalDuplicateSummary refresh_external_duplicates(
        const std::filesystem::path& root,std::stop_token stop={},const ExternalHook& hook={},
        std::optional<RuntimeSettings> settings_override={});
    [[nodiscard]] ExternalPage external_duplicates_page(const ExternalCursor& cursor,
        std::size_t limit=256) const;
    [[nodiscard]] SettingsSnapshot load_settings() const;
    // Compare-and-swap publication; stale writers cannot overwrite changes.
    [[nodiscard]] SettingsSnapshot save_settings(const RuntimeSettings& settings,
        std::uint64_t expected_generation);
    [[nodiscard]] DatabaseUsage database_usage() const;
    [[nodiscard]] CheckpointResult checkpoint_database();
    // Explicit offline compaction of this reconstructible cache. Does not
    // delete or replace an unrelated database, or automatically rebuild one.
    void compact_database();
    // Bounded, path-free diagnostics; not authenticated transaction evidence.
    void record_diagnostic(const DiagnosticEvent& event,std::size_t retain=1024);
    [[nodiscard]] std::vector<DiagnosticRecord> recent_diagnostics(std::size_t limit=128) const;
    // SQLite page allocation limit for this connection. Does not bound WAL or physical disk use.
    [[nodiscard]] std::uint64_t set_database_page_limit(std::uint64_t pages);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
