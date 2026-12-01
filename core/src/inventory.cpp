#include "media/inventory.hpp"
#include <algorithm>
#include <array>
#include <string_view>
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

void issue(Inventory& inventory, const fs::path& path, const std::error_code& ec) {
    inventory.issues.push_back({path, ec.message()});
}
}

MediaKind classify(const fs::path& path) {
    auto extension = path.extension().u8string();
    for (auto& ch : extension) {
        if (ch >= u8'A' && ch <= u8'Z')
            ch = static_cast<char8_t>(ch - u8'A' + u8'a');
    }
    constexpr std::array<std::u8string_view, 15> images{
        u8".jpg", u8".jpeg", u8".png", u8".webp", u8".bmp", u8".gif",
        u8".tif", u8".tiff", u8".heic", u8".heif", u8".avif", u8".dng",
        u8".cr2", u8".nef", u8".arw"};
    constexpr std::array<std::u8string_view, 12> videos{
        u8".mp4", u8".mov", u8".mkv", u8".avi", u8".webm", u8".wmv",
        u8".m4v", u8".mpg", u8".mpeg", u8".mts", u8".m2ts", u8".3gp"};
    if (std::ranges::find(images, extension) != images.end()) return MediaKind::image;
    if (std::ranges::find(videos, extension) != videos.end()) return MediaKind::video;
    return MediaKind::other;
}

Inventory scan(const fs::path& root, std::stop_token stop) {
    Inventory inventory;
    std::error_code ec;
    const auto absolute = fs::absolute(root, ec);
    if (ec) { issue(inventory, root, ec); return inventory; }
    const auto root_status = fs::symlink_status(absolute, ec);
    if (ec) { issue(inventory, absolute, ec); return inventory; }
    const bool root_link = is_link(absolute, root_status, ec);
    if (ec) { issue(inventory, absolute, ec); return inventory; }
    if (root_link || !fs::is_directory(root_status)) {
        inventory.issues.push_back({absolute, "Root must be a real directory."});
        return inventory;
    }

    std::vector<fs::path> pending{absolute};
    while (!pending.empty()) {
        if (stop.stop_requested()) { inventory.cancelled = true; break; }
        auto directory = std::move(pending.back());
        pending.pop_back();
        const auto status = fs::symlink_status(directory, ec);
        if (ec) { issue(inventory, directory, ec); continue; }
        const bool link = is_link(directory, status, ec);
        if (ec) { issue(inventory, directory, ec); continue; }
        if (link || !fs::is_directory(status)) {
            inventory.issues.push_back({directory, "Directory changed during scan."});
            continue;
        }
        fs::directory_iterator it(directory, ec), end;
        if (ec) { issue(inventory, directory, ec); continue; }
        while (it != end) {
            if (stop.stop_requested()) { inventory.cancelled = true; break; }
            const auto entry = *it;
            const auto path = entry.path();
            const auto entry_status = entry.symlink_status(ec);
            if (ec) {
                issue(inventory, path, ec);
            } else {
                const bool entry_link = is_link(path, entry_status, ec);
                if (ec) issue(inventory, path, ec);
                else if (entry_link) ++inventory.skipped_links;
                else if (fs::is_directory(entry_status)) pending.push_back(path);
                else if (fs::is_regular_file(entry_status)) {
                    const auto size = entry.file_size(ec);
                    if (ec) issue(inventory, path, ec);
                    else inventory.files.push_back({path, classify(path), size});
                }
            }
            it.increment(ec);
            if (ec) { issue(inventory, directory, ec); break; }
        }
        if (inventory.cancelled) break;
    }
    std::ranges::sort(inventory.files, {}, &MediaFile::path);
    return inventory;
}
}
