#pragma once
#include <cstddef>
#include <memory>
#include <stop_token>

namespace media {
// Shared cooperative budget for explicitly accounted working buffers.
// Does not represent total process RSS or memory used by third-party libraries.
class ResourceBudget {
    struct State;
    std::shared_ptr<State> state_;
public:
    class Lease {
        friend class ResourceBudget;
        std::shared_ptr<State> state_;
        std::size_t bytes_{};
        Lease(std::shared_ptr<State> state, std::size_t bytes) noexcept;
        void release() noexcept;
    public:
        Lease() noexcept = default;
        ~Lease();
        Lease(Lease&& other) noexcept;
        Lease& operator=(Lease&& other) noexcept;
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
    };
    explicit ResourceBudget(std::size_t capacity);
    [[nodiscard]] Lease acquire(std::size_t bytes, std::stop_token stop = {}) const;
    // Exact nonblocking reservation for nested resources. Fails instead of
    // waiting while the caller may already own part of the same budget.
    [[nodiscard]] Lease acquire_now(std::size_t units) const;
    [[nodiscard]] std::size_t capacity() const noexcept;
    [[nodiscard]] std::size_t used() const;
    [[nodiscard]] std::size_t peak() const;
};
[[nodiscard]] ResourceBudget& shared_buffer_budget();
// Native reader handle reservations, not all OS handles in the process.
[[nodiscard]] ResourceBudget& reader_handle_budget();
}
