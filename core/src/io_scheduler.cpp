#include "media/io_scheduler.hpp"
#include "media/file_reader.hpp"
#include <algorithm>
#include <condition_variable>
#include <list>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>
#include <utility>

namespace media {
struct IoScheduler::Lease::Reservation {
    std::vector<std::uint64_t> volumes;
};
struct IoScheduler::State {
    State(unsigned global, unsigned volume, std::size_t waiters)
        : global_limit(global), volume_limit(volume), max_waiters(waiters) {}
    unsigned global_limit, volume_limit;
    const std::size_t max_waiters;
    mutable std::mutex mutex;
    std::condition_variable_any changed;
    unsigned active{}, peak{};
    std::map<std::uint64_t, unsigned> usage;
    std::list<const Lease::Reservation*> queue;
};

IoScheduler::Lease::Lease() noexcept = default;
IoScheduler::Lease::Lease(std::shared_ptr<State> state,
    std::unique_ptr<Reservation> reservation) noexcept
    : state_(std::move(state)), reservation_(std::move(reservation)) {}
IoScheduler::Lease::~Lease() { release(); }
IoScheduler::Lease::Lease(Lease&& other) noexcept = default;
IoScheduler::Lease& IoScheduler::Lease::operator=(Lease&& other) noexcept {
    if (this != &other) {
        release();
        state_ = std::move(other.state_);
        reservation_ = std::move(other.reservation_);
    }
    return *this;
}
void IoScheduler::Lease::release() noexcept {
    if (!reservation_) return;
    {
        std::lock_guard lock(state_->mutex);
        for (const auto volume : reservation_->volumes) {
            const auto it = state_->usage.find(volume);
            if (--it->second == 0) state_->usage.erase(it);
        }
        --state_->active;
    }
    state_->changed.notify_all();
    reservation_.reset();
    state_.reset();
}
IoScheduler::IoScheduler(unsigned global, unsigned volume, std::size_t waiters)
    : state_(std::make_shared<State>(global, volume, waiters)) {
    if (!global || !volume || volume > global || !waiters)
        throw std::invalid_argument("Invalid I/O admission limits");
}
IoScheduler::Lease IoScheduler::acquire(std::span<const std::uint64_t> volumes,
                                       std::stop_token stop) const {
    if (stop.stop_requested()) throw Cancelled{};
    if (volumes.empty() || volumes.size() > 64)
        throw std::invalid_argument("I/O request requires 1 to 64 volume identifiers");
    auto reservation = std::make_unique<Lease::Reservation>();
    reservation->volumes.assign(volumes.begin(), volumes.end());
    std::ranges::sort(reservation->volumes);
    reservation->volumes.erase(std::unique(reservation->volumes.begin(),
        reservation->volumes.end()), reservation->volumes.end());
    std::unique_lock lock(state_->mutex);
    if (state_->queue.size() >= state_->max_waiters)
        throw std::runtime_error("I/O admission queue is full");
    const auto position = state_->queue.insert(state_->queue.end(), reservation.get());
    const auto remove_waiter = [&] {
        state_->queue.erase(position);
        state_->changed.notify_all();
    };
    try {
        const auto ready = [&] {
            if (state_->queue.front() != reservation.get() || state_->active >= state_->global_limit)
                return false;
            for (const auto volume : reservation->volumes) {
                const auto it = state_->usage.find(volume);
                if (it != state_->usage.end() && it->second >= state_->volume_limit) return false;
            }
            return true;
        };
        if (!state_->changed.wait(lock, stop, ready) || stop.stop_requested()) throw Cancelled{};
        // Allocate every map entry before modifying any counters.
        try {
            for (const auto volume : reservation->volumes) state_->usage.try_emplace(volume, 0);
        } catch (...) {
            for (const auto volume : reservation->volumes) {
                const auto it = state_->usage.find(volume);
                if (it != state_->usage.end() && it->second == 0) state_->usage.erase(it);
            }
            throw;
        }
        for (const auto volume : reservation->volumes) ++state_->usage.find(volume)->second;
        ++state_->active;
        state_->peak = std::max(state_->peak, state_->active);
    } catch (...) {
        remove_waiter();
        throw;
    }
    remove_waiter();
    return Lease(state_, std::move(reservation));
}
void IoScheduler::update_limits(unsigned global,unsigned volume){
    if(!global||global>64||!volume||volume>global)
        throw std::invalid_argument("Invalid I/O admission limits");
    {
        std::lock_guard lock(state_->mutex);
        state_->global_limit=global;
        state_->volume_limit=volume;
    }
    state_->changed.notify_all();
}
unsigned IoScheduler::active() const {
    std::lock_guard lock(state_->mutex);
    return state_->active;
}
unsigned IoScheduler::peak() const {
    std::lock_guard lock(state_->mutex);
    return state_->peak;
}
std::size_t IoScheduler::waiting() const {
    std::lock_guard lock(state_->mutex);
    return state_->queue.size();
}
IoScheduler& shared_io_scheduler() {
    static IoScheduler scheduler;
    return scheduler;
}
}
