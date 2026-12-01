#pragma once
#include "media/file_reader.hpp"
#include "media/feature_vector.hpp"
#include <optional>
#include "media/inventory.hpp"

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

struct CachedFingerprint {
    Fingerprint fingerprint;
    bool hit{};
};

// App-owned local database only. A cache hit is a candidate-generation hint,
// never authorization to mutate a file. The caller must still verify equality.
class FingerprintCache {
public:
    explicit FingerprintCache(const std::filesystem::path& database);
    ~FingerprintCache();
    FingerprintCache(const FingerprintCache&) = delete;
    FingerprintCache& operator=(const FingerprintCache&) = delete;
    [[nodiscard]] CachedFingerprint get(const std::filesystem::path& path,
                                        std::stop_token stop = {});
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
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
