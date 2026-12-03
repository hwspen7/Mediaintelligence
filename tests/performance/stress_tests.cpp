#include "similarity_search/duplicates.hpp"
#include "execution_runtime/parallel.hpp"
#include "file_transactions/rename_plan.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;
namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto p = fs::temp_directory_path() /
                ("media-stress-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Unable to create test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
void scheduler() {
    constexpr std::size_t count = 8192;
    std::vector<std::atomic_uint> visits(count);
    std::atomic_uint active{}, peak{};
    require(media::parallel_for(count, 7, {}, [&](std::size_t index, std::stop_token) {
        const auto n = active.fetch_add(1) + 1;
        auto previous = peak.load();
        while (previous < n && !peak.compare_exchange_weak(previous, n)) {}
        visits[index].fetch_add(1);
        std::this_thread::yield();
        active.fetch_sub(1);
    }), "Parallel dispatch incomplete");
    require(peak.load() <= 7 && active.load() == 0, "Worker budget exceeded");
    for (const auto& v : visits) require(v.load() == 1, "Lost or repeated task");
    for (int round = 0; round < 128; ++round) {
        std::stop_source stop;
        std::atomic_size_t started{};
        require(!media::parallel_for(count, 4, stop.get_token(),
            [&](std::size_t, std::stop_token) {
                started.fetch_add(1);
                stop.request_stop();
            }), "Cancellation not propagated");
        require(started.load() <= 4, "Work admitted after cancellation");
    }
    std::stop_source pre;
    pre.request_stop();
    require(!media::parallel_for(count, 8, pre.get_token(), [](std::size_t, std::stop_token) {
        throw std::runtime_error("Pre-cancelled task executed");
    }), "Pre-cancelled workload accepted");
    bool caught = false;
    try {
        static_cast<void>(media::parallel_for(count, 8, {}, [](std::size_t i, std::stop_token) {
            if (i == 0) throw std::runtime_error("Injected worker failure");
        }));
    } catch (const std::runtime_error&) { caught = true; }
    require(caught, "Worker exception lost");
    require(media::parallel_for(0, 64, {}, [](std::size_t, std::stop_token) {
        throw std::runtime_error("Unexpected task");
    }), "Empty work failed");
}
void duplicates(const fs::path& root) {
    for (int i = 0; i < 128; ++i) {
        auto folder = root / std::to_string(i);
        fs::create_directory(folder);
        const auto payload = std::to_string(1000 + i) + std::string(4096, 'x');
        write(folder / "a.jpg", payload);
        write(folder / "b.png", payload);
        write(folder / "c.mp4", payload);
        write(folder / "d.jpg", std::to_string(2000 + i) + std::string(4096, 'x'));
    }
    const auto inventory = media::scan(root);
    require(inventory.complete() && inventory.files.size() == 512, "Stress inventory mismatch");
    const auto serial = media::find_exact_duplicates(inventory, 1);
    const auto parallel = media::find_exact_duplicates(inventory, 32);
    require(serial.complete() && parallel.complete(), "Stress duplicate report incomplete");
    require(serial.groups.size() == 128 && parallel.groups.size() == 128, "Stress group count");
    for (std::size_t i = 0; i < serial.groups.size(); ++i) {
        require(serial.groups[i].files.size() == 3 && parallel.groups[i].files.size() == 3,
                "False positive or missed duplicate");
        for (std::size_t j = 0; j < 3; ++j)
            require(serial.groups[i].files[j].path == parallel.groups[i].files[j].path,
                    "Serial and parallel results disagree");
    }
    auto repeated = inventory;
    repeated.files.push_back(repeated.files.front());
    const auto invalid = media::find_exact_duplicates(repeated, 4);
    require(!invalid.complete() && invalid.groups.empty(), "Repeated path accepted");
    auto incomplete = inventory;
    incomplete.issues.push_back({root, "Injected discovery failure"});
    const auto withheld = media::find_exact_duplicates(incomplete, 4);
    require(!withheld.complete() && withheld.groups.empty() && withheld.hashed_files == 0,
            "Incomplete inventory published results");
    fs::remove(inventory.files.front().path);
    const auto changed = media::find_exact_duplicates(inventory, 4);
    require(!changed.complete() && changed.groups.empty(), "Partial report published groups");
    require(media::scan(root).files.size() == 511, "Unexpected fixture modification");
}
void edge_cases(const fs::path& root) {
    const auto a = root / "original.jpg";
    write(a, "original data");
    const auto before = media::fingerprint(a);
    const auto old = root / "old.jpg";
    fs::rename(a, old);
    write(a, "original data");
    bool rejected = false;
    try { static_cast<void>(media::equal_contents(a, before.identity, old, before.identity)); }
    catch (const std::exception&) { rejected = true; }
    require(rejected, "Same-content path replacement must be rejected");
    require(!media::scan(root / ".." / root.filename()).complete(), "Parent traversal accepted");
    const auto nested = root / "real-directory";
    fs::create_directory(nested);
    fs::create_directory(nested / "subdirectory");
    write(nested / "subdirectory" / "item.jpg", "content");
    std::error_code dir_link_error;
    fs::create_directory_symlink(nested, root / "dir-link", dir_link_error);
    if (!dir_link_error) {
        require(!media::scan(root / "dir-link" / "subdirectory").complete(),
                "Ancestor symlink root accepted");
        bool ancestor_rejected = false;
        try { static_cast<void>(media::fingerprint(root / "dir-link" / "subdirectory" / "item.jpg")); }
        catch (const std::exception&) { ancestor_rejected = true; }
        require(ancestor_rejected, "Ancestor symlink file accepted");
    } else std::cout << "Directory symlink fixture unavailable: " << dir_link_error.message() << '\n';
    fs::create_directory(root / "occupied.jpg");
    require(!media::plan_renames({{a, "occupied.jpg"}}).valid(), "Directory collision");
    std::error_code ec;
    fs::create_symlink(a, root / "link.jpg", ec);
    if (!ec) {
        bool link_rejected = false;
        try { static_cast<void>(media::fingerprint(root / "link.jpg")); }
        catch (const std::exception&) { link_rejected = true; }
        require(link_rejected, "Symlink fingerprint accepted");
    } else std::cout << "Symlink fixture unavailable: " << ec.message() << '\n';
#ifdef _WIN32
    bool stream_rejected = false;
    try { static_cast<void>(media::fingerprint(fs::path(a.native() + L":hidden"))); }
    catch (const std::exception&) { stream_rejected = true; }
    require(stream_rejected, "Alternate stream path accepted");
    {
        media::FileReader held(nested / "subdirectory" / "item.jpg");
        std::error_code move_error;
        fs::rename(nested, root / "moved-directory", move_error);
        require(static_cast<bool>(move_error), "Ancestor rename admitted during read");
        require(held.identity().size == 7, "Held file changed");
    }
    const auto raw = CreateFileW(a.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    require(raw != INVALID_HANDLE_VALUE, "Exclusive fixture open failed");
    bool busy_rejected = false;
    try { static_cast<void>(media::fingerprint(a)); }
    catch (const std::exception&) { busy_rejected = true; }
    CloseHandle(raw);
    require(busy_rejected, "Exclusive writer must block fingerprinting");
#else
    const auto fifo = root / "pipe.jpg";
    require(mkfifo(fifo.c_str(), 0600) == 0, "FIFO fixture failed");
    bool fifo_rejected = false;
    try { static_cast<void>(media::fingerprint(fifo)); }
    catch (const std::exception&) { fifo_rejected = true; }
    require(fifo_rejected, "FIFO must be rejected without blocking");
#endif
    require(media::fingerprint(old).sha256 == before.sha256, "Original content modified");
}
}
int main() {
    try {
        Sandbox sandbox;
        fs::create_directory(sandbox.path / "duplicates");
        fs::create_directory(sandbox.path / "edges");
        scheduler();
        duplicates(sandbox.path / "duplicates");
        edge_cases(sandbox.path / "edges");
        std::cout << "Stress and adversarial fixture tests passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
