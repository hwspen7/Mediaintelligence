#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stop_token>

namespace media {
enum class WatchResult { changed, rescan_required, timeout, cancelled };

// Windows-only conservative invalidation source. The watch is armed before
// construction returns and rearmed before a change is delivered. No paths
// from notification buffers are trusted, and no database or file is modified.
// Both changed and rescan_required mean the indexed root must be refreshed.
// Construction, wait and destruction must not overlap on multiple threads.
class DirectoryWatcher {
    struct State;
    std::unique_ptr<State> state_;
public:
    explicit DirectoryWatcher(const std::filesystem::path& root);
    ~DirectoryWatcher();
    DirectoryWatcher(const DirectoryWatcher&) = delete;
    DirectoryWatcher& operator=(const DirectoryWatcher&) = delete;
    [[nodiscard]] WatchResult wait(std::uint32_t timeout_ms,
                                   std::stop_token stop = {});
};
}
