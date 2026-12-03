#include "execution_runtime/io_scheduler.hpp"
#include "storage_engine/file_reader.hpp"
#include "execution_runtime/platform_resources.hpp"
#include <chrono>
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
    std::vector<std::uint32_t> disks;
};
struct IoScheduler::State {
    State(unsigned global, unsigned volume, std::size_t waiters)
        : global_limit(global), volume_limit(volume), max_waiters(waiters) {}
    unsigned global_limit, volume_limit;
    unsigned pressure_cap=64;
    const std::size_t max_waiters;
    mutable std::mutex mutex;
    std::condition_variable_any changed;
    unsigned active{}, peak{};
    std::map<std::uint64_t, unsigned> usage;
    std::map<std::uint32_t,unsigned> disk_usage;
    std::map<std::uint64_t,std::vector<std::uint32_t>> topology;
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
        for(const auto disk:reservation_->disks){
            const auto it=state_->disk_usage.find(disk);
            if(--it->second==0)state_->disk_usage.erase(it);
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
    for(const auto volume:reservation->volumes){
        const auto found=state_->topology.find(volume);
        if(found!=state_->topology.end())
            reservation->disks.insert(reservation->disks.end(),found->second.begin(),found->second.end());
    }
    std::ranges::sort(reservation->disks);
    reservation->disks.erase(std::unique(reservation->disks.begin(),reservation->disks.end()),reservation->disks.end());
    const auto position = state_->queue.insert(state_->queue.end(), reservation.get());
    const auto remove_waiter = [&] {
        state_->queue.erase(position);
        state_->changed.notify_all();
    };
    try {
        const auto ready = [&] {
            if (state_->queue.front() != reservation.get() || state_->active >= std::min(state_->global_limit,state_->pressure_cap))
                return false;
            for (const auto volume : reservation->volumes) {
                const auto it = state_->usage.find(volume);
                if (it != state_->usage.end() && it->second >= std::min(state_->volume_limit,state_->pressure_cap)) return false;
            }
            for(const auto disk:reservation->disks){
                const auto it=state_->disk_usage.find(disk);
                if(it!=state_->disk_usage.end()&&it->second>=std::min(state_->volume_limit,state_->pressure_cap))return false;
            }
            return true;
        };
        if (!state_->changed.wait(lock, stop, ready) || stop.stop_requested()) throw Cancelled{};
        // Allocate every map entry before modifying any counters.
        try {
            for (const auto volume : reservation->volumes) state_->usage.try_emplace(volume, 0);
            for(const auto disk:reservation->disks)state_->disk_usage.try_emplace(disk,0);
        } catch (...) {
            for (const auto volume : reservation->volumes) {
                const auto it = state_->usage.find(volume);
                if (it != state_->usage.end() && it->second == 0) state_->usage.erase(it);
            }
            for(const auto disk:reservation->disks){
                const auto it=state_->disk_usage.find(disk);
                if(it!=state_->disk_usage.end()&&!it->second)state_->disk_usage.erase(it);
            }
            throw;
        }
        for (const auto volume : reservation->volumes) ++state_->usage.find(volume)->second;
        for(const auto disk:reservation->disks)++state_->disk_usage.find(disk)->second;
        ++state_->active;
        state_->peak = std::max(state_->peak, state_->active);
    } catch (...) {
        remove_waiter();
        throw;
    }
    remove_waiter();
    return Lease(state_, std::move(reservation));
}
void IoScheduler::register_volume_disks(std::uint64_t volume,std::span<const std::uint32_t> disks){
    if(disks.empty()||disks.size()>64)throw std::invalid_argument("Invalid physical disk mapping");
    std::vector<std::uint32_t> values(disks.begin(),disks.end());
    std::ranges::sort(values);
    values.erase(std::unique(values.begin(),values.end()),values.end());
    std::lock_guard lock(state_->mutex);
    if(state_->active||!state_->queue.empty())throw std::runtime_error("Topology update requires quiescence");
    if(!state_->topology.contains(volume)&&state_->topology.size()>=256)
        throw std::runtime_error("Volume mapping limit exceeded");
    state_->topology.insert_or_assign(volume,std::move(values));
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
void IoScheduler::update_pressure_cap(unsigned cap){
    if(!cap||cap>64)throw std::invalid_argument("Invalid I/O pressure cap");
    {
        std::lock_guard lock(state_->mutex);
        state_->pressure_cap=cap;
    }
    state_->changed.notify_all();
}
unsigned IoScheduler::effective_limit() const{
    std::lock_guard lock(state_->mutex);
    return std::min(state_->global_limit,state_->pressure_cap);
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
void refresh_shared_io_pressure(){
    static std::mutex sample_lock;
    static MemoryPressureController controller;
    static auto next=std::chrono::steady_clock::time_point::min();
    std::unique_lock lock(sample_lock,std::try_to_lock);
    if(!lock.owns_lock())return;
    const auto now=std::chrono::steady_clock::now();
    if(now<next)return;
    next=now+std::chrono::seconds(1);
    const auto level=controller.observe(discover_hardware());
    shared_io_scheduler().update_pressure_cap(
        level==MemoryPressure::critical?1u:level==MemoryPressure::constrained?2u:64u);
}

}
