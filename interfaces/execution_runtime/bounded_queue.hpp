#pragma once
#include "storage_engine/file_reader.hpp"
#include <condition_variable>
#include <limits>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
namespace media {
// Bounded FIFO, cooperative cancellation, drain-on-close. The caller must
// join all participants before destruction. Both item count and declared payload weight are bounded.
template<class T> class BoundedQueue {
    static_assert(std::is_nothrow_move_constructible_v<T>);
    const std::size_t capacity_,byte_capacity_;
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    struct Item { T value; std::size_t weight; };
    std::deque<Item> queue_;
    std::size_t peak_{},bytes_{},peak_bytes_{};
    bool closed_{};
public:
    explicit BoundedQueue(std::size_t capacity,std::size_t byte_capacity=(std::numeric_limits<std::size_t>::max)()):capacity_(capacity),byte_capacity_(byte_capacity){
        if(!capacity||capacity>65536||!byte_capacity)throw std::invalid_argument("Invalid queue capacity");
    }
    bool push(T value,std::stop_token stop={},std::size_t weight=1){
        if(!weight||weight>byte_capacity_)throw std::invalid_argument("Queue item exceeds byte capacity");
        std::unique_lock lock(mutex_);
        if(!changed_.wait(lock,stop,[&]{return closed_||(queue_.size()<capacity_&&weight<=byte_capacity_-bytes_);})||
           stop.stop_requested())throw Cancelled{};
        if(closed_)return false;
        queue_.push_back({std::move(value),weight});
        bytes_+=weight;
        if(bytes_>peak_bytes_)peak_bytes_=bytes_;
        if(queue_.size()>peak_)peak_=queue_.size();
        changed_.notify_all();return true;
    }
    [[nodiscard]] std::optional<T> pop(std::stop_token stop={}){
        std::unique_lock lock(mutex_);
        if(!changed_.wait(lock,stop,[&]{return closed_||!queue_.empty();})||
           stop.stop_requested())throw Cancelled{};
        if(queue_.empty())return {};
        std::optional<T> result(std::in_place,std::move(queue_.front().value));
        bytes_-=queue_.front().weight;
        queue_.pop_front();changed_.notify_all();return result;
    }
    void close(){
        std::lock_guard lock(mutex_);closed_=true;changed_.notify_all();
    }
    [[nodiscard]] std::size_t peak_bytes() const{
        std::lock_guard lock(mutex_);return peak_bytes_;
    }
    [[nodiscard]] std::size_t peak() const{
        std::lock_guard lock(mutex_);return peak_;
    }
};
}
