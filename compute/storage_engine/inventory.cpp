#include <iterator>
#include "storage_engine/inventory.hpp"
#include "system_security/path_policy.hpp"
#include <algorithm>
#include <array>
#include <string_view>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace media {
namespace {
bool is_link(const fs::path& path, const fs::file_status status,
             std::error_code& ec) {
    ec.clear();
    if (fs::is_symlink(status)) return true;
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        ec = std::error_code(static_cast<int>(GetLastError()), std::system_category());
        return false;
    }
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    static_cast<void>(path);
    return false;
#endif
}

void issue(ScanSummary& summary, const fs::path& path, std::string message,
           std::size_t max_details) {
    ++summary.issue_count;
    if (summary.issues.size() < max_details)
        summary.issues.push_back({path, std::move(message)});
}
}

MediaKind classify(const fs::path& path) {
    auto extension = path.extension().u8string();
    for (auto& ch : extension) {
        if (ch >= u8'A' && ch <= u8'Z')
            ch = static_cast<char8_t>(ch - u8'A' + u8'a');
    }
    constexpr std::u8string_view images[]{
        u8".jpg",u8".jpeg",u8".jpe",u8".jfif",u8".png",u8".apng",u8".webp",u8".bmp",u8".dib",u8".gif",
        u8".tif",u8".tiff",u8".heic",u8".heif",u8".avif",u8".ico",u8".jxr",u8".wdp",u8".hdp",
        u8".raw",u8".dng",u8".cr2",u8".cr3",u8".nef",u8".arw",u8".orf",u8".raf",u8".rw2",u8".pef",u8".srw",
        u8".jxl",u8".jp2",u8".j2k",u8".tga",u8".psd",u8".exr",u8".hdr",u8".ppm",u8".pgm",u8".pbm",u8".svg"};
    constexpr std::array<std::u8string_view, 12> videos{
        u8".mp4", u8".mov", u8".mkv", u8".avi", u8".webm", u8".wmv",
        u8".m4v", u8".mpg", u8".mpeg", u8".mts", u8".m2ts", u8".3gp"};
    if (std::ranges::find(images, extension) != std::end(images)) return MediaKind::image;
    if (std::ranges::find(videos, extension) != videos.end()) return MediaKind::video;
    return MediaKind::other;
}

ScanSummary scan_stream(const fs::path& root, const FileVisitor& visitor,
                        std::stop_token stop, std::size_t max_depth,
                        std::size_t max_issue_details) {
    ScanSummary summary;
    if (!visitor || max_depth == 0) throw std::invalid_argument("Invalid scan options");
    if (stop.stop_requested()) { summary.cancelled = true; return summary; }
    fs::path absolute;
    try {
        absolute = checked_absolute_path(root);
        require_real_directory_chain(absolute);
    } catch (const std::exception& error) {
        issue(summary, root, error.what(), max_issue_details);
        return summary;
    }
    struct Frame {
        fs::path directory;
        fs::directory_iterator iterator;
    };
    std::vector<Frame> stack;
    const auto enter = [&](const fs::path& path) {
        if (stack.size() >= max_depth) {
            issue(summary, path, "Directory depth exceeds scan limit", max_issue_details);
            return;
        }
        try { require_real_directory_chain(path); }
        catch (const std::exception& error) {
            issue(summary, path, error.what(), max_issue_details);
            return;
        }
        std::error_code ec;
        fs::directory_iterator it(path, ec);
        if (ec) { issue(summary, path, ec.message(), max_issue_details); return; }
        stack.push_back({path, std::move(it)});
        summary.peak_depth = std::max(summary.peak_depth, stack.size());
    };
    enter(absolute);
    const fs::directory_iterator end;
    while (!stack.empty()) {
        if (stop.stop_requested()) { summary.cancelled = true; break; }
        auto& frame = stack.back();
        if (frame.iterator == end) { stack.pop_back(); continue; }
        const auto entry = *frame.iterator;
        std::error_code ec;
        frame.iterator.increment(ec);
        if (ec) {
            issue(summary, frame.directory, ec.message(), max_issue_details);
            frame.iterator = end;
        }
        const auto path = entry.path();
        const auto status = entry.symlink_status(ec);
        if (ec) { issue(summary, path, ec.message(), max_issue_details); continue; }
        const bool link = is_link(path, status, ec);
        if (ec) { issue(summary, path, ec.message(), max_issue_details); continue; }
        if (link) { ++summary.skipped_links; continue; }
        if (fs::is_directory(status)) { enter(path); continue; }
        if (!fs::is_regular_file(status)) continue;
        const auto size = entry.file_size(ec);
        if (ec) { issue(summary, path, ec.message(), max_issue_details); continue; }
        ++summary.files;
        if (!visitor({path, classify(path), size})) { summary.cancelled = true; break; }
    }
    if (stop.stop_requested()) summary.cancelled = true;
    return summary;
}

Inventory scan(const fs::path& root, std::stop_token stop) {
    Inventory inventory;
    const auto summary = scan_stream(root, [&](const MediaFile& file) {
        inventory.files.push_back(file);
        return true;
    }, stop);
    inventory.issues = summary.issues;
    if (summary.issue_count > inventory.issues.size())
        inventory.issues.push_back({root, "Additional scan errors omitted"});
    inventory.skipped_links = summary.skipped_links;
    inventory.cancelled = summary.cancelled;
    std::ranges::sort(inventory.files, {}, &MediaFile::path);
    return inventory;
}
}
