#include "storage_engine/inventory.hpp"
#include "similarity_search/fingerprint_cache.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <set>

namespace fs = std::filesystem;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto p = fs::temp_directory_path() /
                ("media-stream-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Cannot create test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& p) {
    std::ofstream out(p, std::ios::binary);
    out << "fixture";
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
}
int main() {
    try {
        Sandbox sandbox;
        const auto root = sandbox.path / "library";
        fs::create_directory(root);
        for (int i = 0; i < 64; ++i) {
            const auto dir = root / std::to_string(i);
            fs::create_directory(dir);
            for (int j = 0; j < 32; ++j) write(dir / (std::to_string(j) + ".jpg"));
        }
        std::set<fs::path> paths;
        const auto stream = media::scan_stream(root, [&](const media::MediaFile& file) {
            require(file.size == 7 && file.kind == media::MediaKind::image, "Incorrect streamed metadata");
            require(paths.insert(file.path).second, "Repeated file");
            return true;
        });
        require(stream.complete() && stream.files == 2048 && stream.peak_depth == 2, "Streaming count or depth");
        const auto inventory = media::scan(root);
        require(inventory.complete() && inventory.files.size() == paths.size(), "Collected scan mismatch");
        for (const auto& file : inventory.files) require(paths.contains(file.path), "Missing streamed file");
        std::size_t seen = 0;
        const auto stopped = media::scan_stream(root, [&](const media::MediaFile&) { return ++seen < 17; });
        require(stopped.cancelled && stopped.files == 17, "Visitor backpressure or cancellation failed");
        std::stop_source stop;
        seen = 0;
        const auto cancelled = media::scan_stream(root, [&](const media::MediaFile&) {
            if (++seen == 23) stop.request_stop();
            return true;
        }, stop.get_token());
        require(cancelled.cancelled && cancelled.files == 23, "Mid-stream cancellation failed");
        bool threw = false;
        try {
            static_cast<void>(media::scan_stream(root, [](const media::MediaFile&) -> bool {
                throw std::runtime_error("Injected visitor failure");
            }));
        } catch (const std::runtime_error&) { threw = true; }
        require(threw, "Visitor failure swallowed");
        const auto limited = media::scan_stream(root, [](const media::MediaFile&) { return true; },
                                                {}, 1, 3);
        require(!limited.complete() && limited.issue_count == 64 && limited.issues.size() == 3 &&
                limited.files == 0 && limited.peak_depth == 1, "Depth or error budget failed");
        media::FingerprintCache cache(sandbox.path / "index.sqlite");
        const auto published = cache.refresh_inventory(root);
        require(published.published && published.added == 2048 &&
                cache.inventory_snapshot(root).files.size() == 2048, "Streaming index mismatch");
        const auto unchanged = cache.refresh_inventory(root);
        require(unchanged.published && unchanged.unchanged == 2048, "Streaming index parity");
        std::cout << "Streaming inventory tests passed.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
