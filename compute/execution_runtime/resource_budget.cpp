#include "execution_runtime/resource_budget.hpp"
#include "storage_engine/file_reader.hpp"
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace media {
struct ResourceBudget::State {
    explicit State(std::size_t value) : capacity(value) {}
    const std::size_t capacity;
    std::size_t used{};
    std::size_t peak{};
    std::mutex mutex;
    std::condition_variable_any available;
};

ResourceBudget::Lease::Lease(std::shared_ptr<State> state, std::size_t bytes) noexcept
    : state_(std::move(state)), bytes_(bytes) {}
ResourceBudget::Lease::~Lease() { release(); }
ResourceBudget::Lease::Lease(Lease&& other) noexcept
    : state_(std::move(other.state_)), bytes_(std::exchange(other.bytes_, 0)) {}
ResourceBudget::Lease& ResourceBudget::Lease::operator=(Lease&& other) noexcept {
    if (this != &other) {
        release();
        state_ = std::move(other.state_);
        bytes_ = std::exchange(other.bytes_, 0);
    }
    return *this;
}
void ResourceBudget::Lease::release() noexcept {
    if (!state_) return;
    {
        std::lock_guard lock(state_->mutex);
        state_->used -= bytes_;
    }
    state_->available.notify_all();
    state_.reset();
    bytes_ = 0;
}
ResourceBudget::ResourceBudget(std::size_t capacity) : state_(std::make_shared<State>(capacity)) {
    if (!capacity) throw std::invalid_argument("Resource capacity must be positive");
}
ResourceBudget::Lease ResourceBudget::acquire(std::size_t bytes, std::stop_token stop) const {
    if (bytes > state_->capacity) throw std::invalid_argument("Requested resource exceeds capacity");
    std::unique_lock lock(state_->mutex);
    if (!state_->available.wait(lock, stop, [&] {
            return bytes <= state_->capacity - state_->used;
        }) || stop.stop_requested()) throw Cancelled{};
    state_->used += bytes;
    state_->peak = std::max(state_->peak, state_->used);
    return Lease(state_, bytes);
}
ResourceBudget::Lease ResourceBudget::acquire_now(std::size_t units) const {
    if(!units||units>state_->capacity)throw std::invalid_argument("Invalid resource reservation");
    std::lock_guard guard(state_->mutex);
    if(units>state_->capacity-state_->used)throw std::runtime_error("Native resource budget exhausted");
    state_->used+=units;
    state_->peak=std::max(state_->peak,state_->used);
    return Lease(state_,units);
}
std::size_t ResourceBudget::capacity() const noexcept { return state_->capacity; }
std::size_t ResourceBudget::used() const {
    std::lock_guard lock(state_->mutex);
    return state_->used;
}
std::size_t ResourceBudget::peak() const {
    std::lock_guard lock(state_->mutex);
    return state_->peak;
}
ResourceBudget& shared_buffer_budget() {
    static ResourceBudget budget(16 * file_read_block_bytes);
    return budget;
}
ResourceBudget& reader_handle_budget(){
#ifdef _WIN32
    static ResourceBudget budget(4096);
#else
    static ResourceBudget budget(256);
#endif
    return budget;
}

}
