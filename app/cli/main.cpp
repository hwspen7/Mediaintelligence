#include "media/inventory.hpp"
#include <iostream>

namespace {
int run(const std::filesystem::path& root) {
    const auto result = media::scan(root);
    std::size_t images = 0, videos = 0, other = 0;
    for (const auto& file : result.files) {
        switch (file.kind) {
            case media::MediaKind::image: ++images; break;
            case media::MediaKind::video: ++videos; break;
            case media::MediaKind::other: ++other; break;
        }
    }
    std::cout << "Images: " << images << "\nVideos: " << videos
              << "\nOther: " << other << "\nSkipped links: " << result.skipped_links
              << "\nIssues: " << result.issues.size() << '\n';
    for (const auto& issue : result.issues) {
        const auto path = issue.path.u8string();
        std::cerr.write(reinterpret_cast<const char*>(path.data()),
                        static_cast<std::streamsize>(path.size()));
        std::cerr << ": " << issue.message << '\n';
    }
    return result.complete() ? 0 : 1;
}
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (argc != 2) {
        std::cerr << "Usage: media_cli <directory>\n";
        return 2;
    }
    try { return run(std::filesystem::path(argv[1])); }
    catch (const std::exception& e) {
        std::cerr << "Scan failed: " << e.what() << '\n';
        return 1;
    }
}
