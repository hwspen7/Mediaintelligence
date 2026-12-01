#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace media {
enum class MediaKind { image, video, other };

struct MediaFile {
    std::filesystem::path path;
    MediaKind kind;
    std::uintmax_t size;
};

struct ScanIssue {
    std::filesystem::path path;
    std::string message;
};

struct Inventory {
    std::vector<MediaFile> files;
    std::vector<ScanIssue> issues;
    std::size_t skipped_links = 0;
    bool cancelled = false;
    [[nodiscard]] bool complete() const noexcept {
        return !cancelled && issues.empty();
    }
};

// Streaming discovery holds directory iterators proportional to tree depth.
// Callback execution is synchronous, providing natural backpressure. Returning
// false stops the walk; exceptions propagate. Enumeration order is unspecified.
struct ScanSummary {
    std::size_t files{}, skipped_links{}, issue_count{}, peak_depth{};
    bool cancelled{};
    std::vector<ScanIssue> issues;
    [[nodiscard]] bool complete() const noexcept { return !cancelled && issue_count == 0; }
};
using FileVisitor = std::function<bool(const MediaFile&)>;
[[nodiscard]] ScanSummary scan_stream(const std::filesystem::path& root,
    const FileVisitor& visitor, std::stop_token stop = {}, std::size_t max_depth = 256,
    std::size_t max_issue_details = 256);

// Read-only discovery. Extension classification is provisional, not content validation.
// A cancelled or incomplete inventory must not be used for automatic file operations.
[[nodiscard]] MediaKind classify(const std::filesystem::path& path);
[[nodiscard]] Inventory scan(const std::filesystem::path& root,
                             std::stop_token stop = {});
}
