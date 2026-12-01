#pragma once
#include <cstdint>
#include <mutex>
#include <condition_variable>
#include <stop_token>

namespace media {
enum class TaskPhase { pending, running, paused, cancelling, succeeded, failed, cancelled };
struct TaskSnapshot {
    TaskPhase phase{};
    std::uint64_t completed{}, total{};
};
class TaskLifecycle {
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    TaskSnapshot state_;
    std::stop_source stop_;
public:
    explicit TaskLifecycle(std::uint64_t total);
    [[nodiscard]] TaskSnapshot snapshot() const;
    [[nodiscard]] std::stop_token token() const noexcept { return stop_.get_token(); }
    void start();
    void pause();
    void resume();
    void advance(std::uint64_t count);
    // Wait for permission to begin a new unit; does not stop in-flight work.
    [[nodiscard]] bool checkpoint(std::stop_token group_stop = {});
    // Completion of a previously admitted unit, including during pause.
    void complete_unit();
    void cancel();
    void finish(bool success);
};
}
