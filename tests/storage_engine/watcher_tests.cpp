#include "storage_engine/directory_watcher.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
#ifdef _WIN32
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto p = fs::temp_directory_path() /
                ("media-watch-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Cannot create watch fixture");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
bool dirty(media::WatchResult result) {
    return result == media::WatchResult::changed || result == media::WatchResult::rescan_required;
}
void write(const fs::path& path) {
    std::ofstream out(path, std::ios::binary);
    out << "fixture";
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
#endif
}
int main() {
    try {
#ifdef _WIN32
        Sandbox sandbox;
        const auto root = sandbox.path / "library";
        fs::create_directories(root / "nested");
        {
            media::DirectoryWatcher watcher(root);
            require(watcher.wait(20) == media::WatchResult::timeout, "Idle watch did not time out");
            write(root / "nested" / "a.jpg");
            require(dirty(watcher.wait(5000)), "Recursive create notification missing");
        }
        {
            media::DirectoryWatcher watcher(root);
            fs::rename(root / "nested" / "a.jpg", root / "nested" / "b.jpg");
            require(dirty(watcher.wait(5000)), "Rename notification missing");
        }
        {
            media::DirectoryWatcher watcher(root);
            write(root / "nested" / "b.jpg");
            require(dirty(watcher.wait(5000)), "Write notification missing");
            fs::remove(root / "nested" / "b.jpg");
            require(dirty(watcher.wait(5000)), "Watch did not rearm");
        }
        {
            media::DirectoryWatcher watcher(root);
            std::stop_source pre;
            pre.request_stop();
            require(watcher.wait(5000, pre.get_token()) == media::WatchResult::cancelled,
                    "Pre-cancelled watch did not return");
            std::stop_source stop;
            std::jthread cancel([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                stop.request_stop();
            });
            require(watcher.wait(5000, stop.get_token()) == media::WatchResult::cancelled,
                    "Waiting watch did not cancel");
        }
        bool missing = false;
        try { media::DirectoryWatcher watcher(root / "missing"); }
        catch (const std::exception&) { missing = true; }
        require(missing, "Missing directory accepted");
        write(root / "file.jpg");
        bool regular = false;
        try { media::DirectoryWatcher watcher(root / "file.jpg"); }
        catch (const std::exception&) { regular = true; }
        require(regular, "Regular file accepted as watch root");
        require(fs::exists(root / "file.jpg"), "Watch changed file");
        std::cout << "Native directory notification tests passed.\n";
#else
        bool unsupported = false;
        try { media::DirectoryWatcher watcher(fs::current_path()); }
        catch (const std::exception&) { unsupported = true; }
        require(unsupported, "Unsupported watcher silently succeeded");
        std::cout << "Unsupported native watch rejected.\n";
#endif
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
