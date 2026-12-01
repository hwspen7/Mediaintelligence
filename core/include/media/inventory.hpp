#pragma once
#include <cstdint>
#include <filesystem>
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

// Read-only discovery. Extension classification is provisional, not content validation.
// A cancelled or incomplete inventory must not be used for automatic file operations.
[[nodiscard]] MediaKind classify(const std::filesystem::path& path);
[[nodiscard]] Inventory scan(const std::filesystem::path& root,
                             std::stop_token stop = {});
}
