#pragma once
#include <cstdint>
#include <optional>
#include <limits>
#include <stdexcept>
namespace media {
// A requested sampling cadence cannot be realized by distinct decoded
// frames. This is separate from invalid timestamps and resource limits.
class VideoSamplingCadenceUnavailable : public std::runtime_error {
public:
    static constexpr const char* message="Requested video sampling cadence unavailable";
    VideoSamplingCadenceUnavailable():std::runtime_error(message){}
};
// Content-relative time, not container-global A/V synchronization time.
// Duration, when available, bounds the half-open presentation interval.
class VideoSamplingClock {
    std::uint64_t period_,duration_,nominal_{};
    std::int64_t origin_{-1},previous_{-1};
    unsigned count_{},limit_;
public:
    struct Point {std::uint32_t nominal_ms,actual_ms;};
    VideoSamplingClock(unsigned period,unsigned limit,std::uint64_t duration=0):
        period_(static_cast<std::uint64_t>(period)*10000),duration_(duration),limit_(limit){
        if((period!=0&&period!=250&&period!=1000&&period!=5000)||!limit||limit>65536)
            throw std::invalid_argument("Invalid video sampling clock policy");
    }
    std::optional<Point> observe(std::int64_t timestamp){
        if(timestamp<0||timestamp<previous_)throw std::runtime_error("Invalid video timestamp order");
        if(origin_<0)origin_=timestamp;
        previous_=timestamp;
        const auto elapsed=static_cast<std::uint64_t>(timestamp-origin_);
        if(!period_){
            if(count_>=limit_||elapsed/10000>std::numeric_limits<std::uint32_t>::max())
                throw std::runtime_error("Excessive all-frame video sampling");
            const auto ms=elapsed/10000;
            if(count_&&ms<=nominal_)throw std::runtime_error("Nonunique all-frame millisecond timestamp");
            nominal_=ms;++count_;
            return Point{static_cast<std::uint32_t>(ms),static_cast<std::uint32_t>(ms)};
        }
        if(elapsed<nominal_||(duration_&&(nominal_>=duration_||elapsed>=duration_)))return {};
        if(count_>=limit_||elapsed/10000>std::numeric_limits<std::uint32_t>::max())
            throw std::runtime_error("Excessive video sampling");
        if(elapsed-nominal_>period_/2)throw VideoSamplingCadenceUnavailable{};
        const Point result{static_cast<std::uint32_t>(nominal_/10000),
                           static_cast<std::uint32_t>(elapsed/10000)};
        nominal_+=period_;++count_;
        return result;
    }
    unsigned count() const noexcept{return count_;}
};
}
