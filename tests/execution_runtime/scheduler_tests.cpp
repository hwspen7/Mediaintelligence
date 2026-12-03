#include "execution_runtime/io_scheduler.hpp"
#include "system_security/mutation_gate.hpp"
#include "storage_engine/file_reader.hpp"
#include "execution_runtime/parallel.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template<class F> void must_fail(F task) {
    bool failed = false;
    try { task(); } catch (const std::exception&) { failed = true; }
    require(failed, "Invalid request succeeded");
}
template<class F> void wait_until(F ready) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error("Waiter did not reach checkpoint");
        std::this_thread::sleep_for(1ms);
    }
}
void concurrent_budget() {
    media::IoScheduler scheduler(4, 2);
    std::array<std::atomic_uint, 4> volume_use{};
    std::atomic_uint active{};
    require(media::parallel_for(4096, 32, {}, [&](std::size_t i, std::stop_token stop) {
        const auto a = i % 4, b = (i + 1) % 4;
        const std::array<std::uint64_t, 3> ids{a, b, a};
        auto lease = scheduler.acquire(ids, stop);
        require(active.fetch_add(1) + 1 <= 4, "Global admission exceeded");
        require(volume_use[a].fetch_add(1) + 1 <= 2, "Volume admission exceeded");
        require(volume_use[b].fetch_add(1) + 1 <= 2, "Volume admission exceeded");
        std::this_thread::yield();
        volume_use[b].fetch_sub(1);
        volume_use[a].fetch_sub(1);
        active.fetch_sub(1);
    }), "Concurrent admission cancelled");
    require(scheduler.active() == 0 && scheduler.waiting() == 0 &&
            scheduler.peak() <= 4, "Admission leaked");
    for (const auto& count : volume_use) require(count.load() == 0, "Volume reservation leaked");
}
void queue_tests() {
    media::IoScheduler scheduler(2, 1, 1);
    const std::array<std::uint64_t, 1> a{7};
    const std::array<std::uint64_t, 1> b{8};
    auto held = scheduler.acquire(a);
    std::atomic_bool cancelled{};
    std::jthread waiter([&](std::stop_token stop) {
        try { auto lease = scheduler.acquire(a, stop); }
        catch (const media::Cancelled&) { cancelled.store(true); }
    });
    wait_until([&] { return scheduler.waiting() == 1; });
    must_fail([&] { auto lease = scheduler.acquire(b); });
    waiter.request_stop();
    waiter.join();
    require(cancelled.load() && scheduler.waiting() == 0 && scheduler.active() == 1,
            "Cancelled request leaked queue entry");
    {
        auto independent = scheduler.acquire(b);
        require(scheduler.active() == 2, "Independent volume not admitted");
        independent = std::move(held);
        require(scheduler.active() == 1, "Lease move leaked capacity");
    }
    require(scheduler.active() == 0, "Lease destruction leaked capacity");
    must_fail([&] { auto lease = scheduler.acquire({}); });
    std::stop_source stop;
    stop.request_stop();
    must_fail([&] { auto lease = scheduler.acquire(a, stop.get_token()); });
    must_fail([] { media::IoScheduler invalid(1, 2); });
}
void fifo_test() {
    media::IoScheduler scheduler(2, 1);
    const std::array<std::uint64_t, 1> a{1};
    const std::array<std::uint64_t, 1> b{2};
    auto held = scheduler.acquire(a);
    std::atomic_uint sequence{}, first{}, second{};
    std::jthread older([&](std::stop_token stop) {
        try { auto lease = scheduler.acquire(a, stop); first.store(++sequence); }
        catch (const media::Cancelled&) {}
    });
    wait_until([&] { return scheduler.waiting() == 1; });
    std::jthread newer([&](std::stop_token stop) {
        try { auto lease = scheduler.acquire(b, stop); second.store(++sequence); }
        catch (const media::Cancelled&) {}
    });
    wait_until([&] { return scheduler.waiting() == 2; });
    require(sequence.load() == 0, "Later request bypassed FIFO queue");
    // FIFO guarantees admission order, not scheduling order after acquire.
    held = {};
    older.join();
    newer.join();
    require(first.load() != 0 && second.load() != 0 && scheduler.waiting() == 0,
            "FIFO queue did not drain");
}
void runtime_limits(){
    media::IoScheduler scheduler(4,2);
    const std::array<std::uint64_t,1> a{7},b{8};
    auto first=scheduler.acquire(a),second=scheduler.acquire(a);
    scheduler.update_pressure_cap(1);
    require(scheduler.effective_limit()==1,"Pressure cap not applied");
    std::atomic_bool admitted{};
    std::jthread pending([&](std::stop_token stop){
        try{auto lease=scheduler.acquire(b,stop);admitted.store(true);}
        catch(const media::Cancelled&){}
    });
    wait_until([&]{return scheduler.waiting()==1;});
    first={};
    require(!admitted.load()&&scheduler.active()==1,"Shrink revoked lease or admitted too early");
    scheduler.update_limits(2,1);
    require(scheduler.effective_limit()==1,"Configuration bypassed pressure cap");
    scheduler.update_pressure_cap(64);
    require(scheduler.effective_limit()==2,"Pressure recovery exceeded configuration");
    pending.join();
    require(admitted.load(),"Limit increase did not wake waiter");
    second={};
    require(scheduler.active()==0,"Runtime limit leaked reservation");
    must_fail([&]{scheduler.update_limits(1,2);});
}
void mutation_tests() {
    media::MutationGate gate;
    {
        const auto held = gate.acquire();
        must_fail([&] { const auto nested = gate.acquire(); });
        std::atomic_bool rejected{};
        std::jthread thread([&] {
            try { const auto competing = gate.acquire(); }
            catch (const std::runtime_error&) { rejected.store(true); }
        });
        thread.join();
        require(rejected.load(), "Concurrent mutation was admitted");
    }
    try {
        const auto held = gate.acquire();
        throw std::runtime_error("Injected failure");
    } catch (const std::runtime_error&) {}
    const auto after = gate.acquire();
}
}
int main() {
    try {
        concurrent_budget();
        queue_tests();
        fifo_test();
        runtime_limits();
        mutation_tests();
        std::cout << "I/O admission and mutation gate tests passed.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
