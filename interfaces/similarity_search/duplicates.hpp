#pragma once
#include "storage_engine/file_reader.hpp"
#include "storage_engine/inventory.hpp"

namespace media {
class FingerprintCache;
class ResourceBudget;
class IoScheduler;
struct VerifiedFile {
    std::filesystem::path path;
    Fingerprint fingerprint;
};
struct DuplicateGroup {
    std::vector<VerifiedFile> files;
};
enum class CandidateCachePolicy { verify, performance_hint };
struct DuplicateReport {
    std::vector<DuplicateGroup> groups;
    std::vector<ScanIssue> issues;
    std::size_t hashed_files{};
    std::size_t cache_hits{};
    std::size_t verified_cache_hits{};
    std::size_t hardlink_aliases{};
    bool cancelled{};
    [[nodiscard]] bool complete() const noexcept { return !cancelled && issues.empty(); }
};
// Results compare the primary byte stream, not all filesystem metadata/streams.
// Incomplete reports publish no groups. Results never authorize removal.
// Default verifies cached candidate digests to prevent poisoned-cache misses.
// Explicit performance_hint may omit true matches if the cache is corrupt.
// Workers are bounded to 1..64, and only equal-size candidates are hashed.
[[nodiscard]] DuplicateReport find_exact_duplicates(const Inventory& inventory,
    unsigned workers = 1, std::stop_token stop = {}, FingerprintCache* cache = nullptr,
    ResourceBudget* buffer_budget = nullptr, IoScheduler* io_scheduler = nullptr,
    CandidateCachePolicy cache_policy = CandidateCachePolicy::verify);
}
