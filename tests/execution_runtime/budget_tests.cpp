#include "execution_runtime/resource_budget.hpp"
#include "similarity_search/duplicates.hpp"
#include "execution_runtime/parallel.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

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
                ("media-budget-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Cannot create test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void budget_tests() {
    media::ResourceBudget budget(1024);
    require(media::parallel_for(4096, 32, {}, [&](std::size_t, std::stop_token stop) {
        auto lease = budget.acquire(256, stop);
        std::this_thread::yield();
        require(budget.used() <= budget.capacity(), "Budget exceeded");
    }), "Budget stress cancelled");
    require(budget.used() == 0 && budget.peak() <= 1024, "Lease accounting failed");
    {
        auto a = budget.acquire(512);
        auto b = budget.acquire(256);
        b = std::move(a);
        require(budget.used() == 512, "Move assignment leaked a reservation");
    }
    require(budget.used() == 0, "Lease release failed");
    try {
        auto lease = budget.acquire(1024);
        throw std::runtime_error("Injected failure");
    } catch (const std::runtime_error&) {}
    require(budget.used() == 0, "Exception leaked a reservation");
    bool rejected = false;
    try { auto lease = budget.acquire(1025); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "Oversized reservation accepted");
    {
        auto held = budget.acquire(1024);
        std::promise<void> entered;
        auto ready = entered.get_future();
        std::atomic_bool cancelled{};
        std::jthread waiting([&](std::stop_token stop) {
            entered.set_value();
            try { auto lease = budget.acquire(1, stop); }
            catch (const media::Cancelled&) { cancelled.store(true); }
        });
        ready.wait();
        waiting.request_stop();
        waiting.join();
        require(cancelled.load() && budget.used() == 1024, "Blocked waiter ignored cancellation");
    }
    require(budget.used() == 0, "Cancelled waiter leaked reservation");
}
void duplicate_budget() {
    Sandbox sandbox;
    for (int i = 0; i < 24; ++i) {
        std::ofstream out(sandbox.path / (std::to_string(i) + ".jpg"), std::ios::binary);
        out << std::string(800000, 'a');
        out.close();
        require(static_cast<bool>(out), "Fixture write failed");
    }
    media::ResourceBudget budget(2 * media::file_read_block_bytes);
    {
        auto& handles=media::reader_handle_budget();
        require(handles.used()==0,"Unexpected reader reservation");
        auto held=handles.acquire_now(handles.capacity()-1);
        bool exhausted=false;
        try{media::FileReader reader(sandbox.path/"0.jpg");}
        catch(const std::runtime_error&){exhausted=true;}
        require(exhausted&&handles.used()==handles.capacity()-1,"Handle budget failed closed");
    }
    require(media::reader_handle_budget().used()==0,"Handle reservation leaked");
    {
        media::FileReader reader(sandbox.path/"0.jpg");
        require(media::reader_handle_budget().used()>0,"Reader did not reserve handles");
    }
    require(media::reader_handle_budget().used()==0,"Reader handles leaked");
    const auto report = media::find_exact_duplicates(media::scan(sandbox.path), 16, {}, nullptr, &budget);
    require(report.complete() && report.groups.size() == 1 && report.groups.front().files.size() == 24,
            "Budgeted duplicate scan changed results");
    require(budget.used() == 0 && budget.peak() == budget.capacity(), "Buffer accounting failed");
    media::ResourceBudget undersized(media::file_read_block_bytes);
    require(!media::find_exact_duplicates(media::scan(sandbox.path), 16, {}, nullptr, &undersized).complete(),
            "Insufficient comparison memory was accepted");
}
}
int main() {
    try {
        budget_tests();
        duplicate_budget();
        std::cout << "Resource budget tests passed.\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
