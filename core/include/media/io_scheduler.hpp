#pragma once
#include <cstdint>
#include <cstddef>
#include <memory>
#include <span>
#include <stop_token>

namespace media {
// Cooperative process-local admission by filesystem volume and registered physical disks.
// Requests acquire all distinct volumes atomically. A FIFO queue prevents
// starvation; head-of-line blocking is an intentional conservative tradeoff.
class IoScheduler {
    struct State;
    std::shared_ptr<State> state_;
public:
    class Lease {
        friend class IoScheduler;
        struct Reservation;
        std::shared_ptr<State> state_;
        std::unique_ptr<Reservation> reservation_;
        Lease(std::shared_ptr<State>, std::unique_ptr<Reservation>) noexcept;
        void release() noexcept;
    public:
        Lease() noexcept;
        ~Lease();
        Lease(Lease&&) noexcept;
        Lease& operator=(Lease&&) noexcept;
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
    };
    explicit IoScheduler(unsigned global_limit = 8, unsigned volume_limit = 2,
                         std::size_t max_waiters = 128);
    [[nodiscard]] Lease acquire(std::span<const std::uint64_t> volumes,
                                std::stop_token stop = {}) const;
    // Shrink without revoking active leases; no further admission until under limit.
    void update_limits(unsigned global_limit,unsigned volume_limit);
    // Topology changes require a quiescent scheduler. Unknown volumes retain
    // their independent volume limit; no physical-sharing guarantee for them.
    void register_volume_disks(std::uint64_t volume,std::span<const std::uint32_t> disks);
    // Independent pressure cap; never raises configured limits or revokes leases.
    void update_pressure_cap(unsigned cap);
    [[nodiscard]] unsigned effective_limit() const;
    [[nodiscard]] unsigned active() const;
    [[nodiscard]] unsigned peak() const;
    [[nodiscard]] std::size_t waiting() const;
};
[[nodiscard]] IoScheduler& shared_io_scheduler();
void refresh_shared_io_pressure();
}
