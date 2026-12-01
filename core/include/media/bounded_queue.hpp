#pragma once
#include "media/file_reader.hpp"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
namespace media {
// Bounded FIFO, cooperative cancellation, drain-on-close. The caller must
// join all participants before destruction. Capacity counts items, not bytes.
template<class T> class BoundedQueue {
    static_assert(std::is_nothrow_move_constructible_v<T>);
    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<T> queue_;
    std::size_t peak_{};
    bool closed_{};
public:
    explicit BoundedQueue(std::size_t capacity):capacity_(capacity){
        if(!capacity||capacity>65536)throw std::invalid_argument("Invalid queue capacity");
    }
    bool push(T value,std::stop_token stop={}){
        std::unique_lock lock(mutex_);
        if(!changed_.wait(lock,stop,[&]{return closed_||queue_.size()<capacity_;})||
           stop.stop_requested())throw Cancelled{};
        if(closed_)return false;
        queue_.push_back(std::move(value));
        if(queue_.size()>peak_)peak_=queue_.size();
        changed_.notify_all();return true;
    }
    [[nodiscard]] std::optional<T> pop(std::stop_token stop={}){
        std::unique_lock lock(mutex_);
        if(!changed_.wait(lock,stop,[&]{return closed_||!queue_.empty();})||
           stop.stop_requested())throw Cancelled{};
        if(queue_.empty())return {};
        std::optional<T> result(std::in_place,std::move(queue_.front()));
        queue_.pop_front();changed_.notify_all();return result;
    }
    void close(){
        std::lock_guard lock(mutex_);closed_=true;changed_.notify_all();
    }
    [[nodiscard]] std::size_t peak() const{
        std::lock_guard lock(mutex_);return peak_;
    }
};
}
