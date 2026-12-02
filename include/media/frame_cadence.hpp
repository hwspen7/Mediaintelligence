#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>
namespace media {
struct FrameCadence {
    std::size_t frames{},intervals{},long_gap_candidates{},missing_nominal_slots{},repeat_transitions{},
        bracketed_hold_runs{},bracketed_hold_transitions{};
    double median_interval_ms{},p95_interval_ms{},max_interval_ms{},nominal_fps{},jitter_mad_ms{};
    bool regular_cadence_supported{};
};
// Decoded PTS and visual changes, not player telemetry. VFR gaps and
// intentional holds cannot be identified as actual dropped frames.
class FrameCadenceAnalyzer {
    FrameCadence result_;
    std::vector<std::uint32_t> gaps_;
    std::uint32_t last_{};
    std::size_t hold_{};
    bool moving_before_{};
public:
    void append(std::uint32_t timestamp,double similarity){
        if(!std::isfinite(similarity)||similarity<0||similarity>1||
           (result_.frames?timestamp<=last_:timestamp!=0)||result_.frames>=65536)
            throw std::invalid_argument("Invalid all-frame cadence evidence");
        if(result_.frames){
            gaps_.push_back(timestamp-last_);
            if(similarity>=.9995){
                ++result_.repeat_transitions;++hold_;
            }else{
                const bool moving=similarity<.98;
                if(hold_>=2&&moving_before_&&moving){++result_.bracketed_hold_runs;result_.bracketed_hold_transitions+=hold_;}
                hold_=0;moving_before_=moving;
            }
        }
        last_=timestamp;++result_.frames;
    }
    [[nodiscard]] FrameCadence finish()const{
        auto out=result_;out.intervals=gaps_.size();
        if(gaps_.empty())return out;
        auto sorted=gaps_;std::sort(sorted.begin(),sorted.end());
        const auto n=sorted.size();
        const auto median=[](const auto& a){const auto k=a.size()/2;return a.size()%2?static_cast<double>(a[k]):
            (static_cast<double>(a[k-1])+a[k])/2;};
        out.median_interval_ms=median(sorted);
        out.p95_interval_ms=sorted[(95*n+99)/100-1];out.max_interval_ms=sorted.back();
        std::vector<double> deviations;deviations.reserve(n);std::size_t regular{};
        const auto tolerance=std::max(1.5,.10*out.median_interval_ms);
        for(auto gap:gaps_){
            const auto d=std::abs(static_cast<double>(gap)-out.median_interval_ms);
            deviations.push_back(d);if(d<=tolerance)++regular;
        }
        std::sort(deviations.begin(),deviations.end());out.jitter_mad_ms=median(deviations);
        out.regular_cadence_supported=n>=8&&regular*5>=n*4;
        if(out.regular_cadence_supported){
            out.nominal_fps=1000/out.median_interval_ms;
            for(auto gap:gaps_)if(gap>1.5*out.median_interval_ms){
                ++out.long_gap_candidates;
                const auto slots=std::llround(gap/out.median_interval_ms);
                if(slots>1&&std::abs(static_cast<double>(gap)-static_cast<double>(slots)*out.median_interval_ms)<=tolerance)
                    out.missing_nominal_slots+=static_cast<std::size_t>(slots-1);
            }
        }
        return out;
    }
};
}
