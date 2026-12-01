#include "media/parallel.hpp"
#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <stdexcept>
#include <vector>

namespace media {
bool parallel_for(std::size_t count, unsigned workers, std::stop_token stop,
                  const std::function<void(std::size_t, std::stop_token)>& task) {
    if (!task) throw std::invalid_argument("Parallel task is required");
    if (stop.stop_requested()) return false;
    std::stop_source internal;
    std::stop_callback callback(stop, [&] { internal.request_stop(); });
    std::atomic_size_t next{0};
    std::exception_ptr failure;
    std::mutex lock;
    const auto thread_count = std::min<std::size_t>(count, std::clamp(workers, 1u, 64u));
    std::vector<std::jthread> threads;
    threads.reserve(thread_count);
    try {
        for (std::size_t i = 0; i < thread_count; ++i) {
            threads.emplace_back([&] {
                while (!stop.stop_requested() && !internal.stop_requested()) {
                    const auto index = next.fetch_add(1, std::memory_order_relaxed);
                    if (index >= count || stop.stop_requested() || internal.stop_requested()) return;
                    try {
                        task(index, internal.get_token());
                    } catch (...) {
                        {
                            std::lock_guard guard(lock);
                            if (!failure) failure = std::current_exception();
                        }
                        internal.request_stop();
                        return;
                    }
                }
            });
        }
    } catch (...) {
        internal.request_stop();
        throw;
    }
    for (auto& thread : threads) thread.join();
    if (failure) std::rethrow_exception(failure);
    return !stop.stop_requested() && !internal.stop_requested();
}
}
