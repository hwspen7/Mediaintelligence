#pragma once
#include "video_processing/video_intelligence.hpp"
namespace media {
// Sample-domain evidence, not frame-cadence or subjective impairment scores.
// Constant memory across decoder pages. Static scenes are not freezes.
struct TemporalDiagnostics {
    std::size_t samples{},transitions{},near_repeats{},repeat_runs{},longest_repeat_run{},flash_candidates{},scene_cut_candidates{};
    double mean_luma_delta{},mean_detail_delta{};
};
class TemporalAnalyzer {
    TemporalDiagnostics out_;
    std::optional<ImageDetail> prior_,older_;
    double prior_mean_{},older_mean_{},prior_delta_{};
    std::uint32_t previous_ms_{};
    std::size_t repeat_run_{};
public:
    void append(const VideoSample& sample){
        if(!sample.has_detail||!sample.pixel_quality)throw std::invalid_argument("Missing temporal evidence");
        const auto mean=sample.pixel_quality->mean_luma;
        if(!std::isfinite(mean)||mean<0||mean>1||(out_.samples&&sample.actual_milliseconds<=previous_ms_))
            throw std::invalid_argument("Invalid temporal sample");
        // Validate the first detail too, not only adjacent comparisons.
        static_cast<void>(compare_detail(sample.detail,sample.detail,0));
        if(prior_){
            const auto d=compare_detail(*prior_,sample.detail,0);
            const auto delta=mean-prior_mean_;
            ++out_.transitions;out_.mean_luma_delta+=std::abs(delta);out_.mean_detail_delta+=1-d.luma_similarity;
            if(d.luma_similarity>=.9995){
                ++out_.near_repeats;
                if(!repeat_run_)++out_.repeat_runs;
                ++repeat_run_;out_.longest_repeat_run=std::max(out_.longest_repeat_run,repeat_run_);
            }else repeat_run_=0;
            if(d.luma_similarity<.75)++out_.scene_cut_candidates;
            if(older_&&std::abs(prior_delta_)>=.12&&std::abs(delta)>=.12&&prior_delta_*delta<0&&
                std::abs(mean-older_mean_)<=.03&&compare_detail(*older_,sample.detail,0).luma_similarity>=.95)
                ++out_.flash_candidates;
            prior_delta_=delta;
        }
        older_=prior_;older_mean_=prior_mean_;prior_=sample.detail;prior_mean_=mean;
        previous_ms_=sample.actual_milliseconds;++out_.samples;
    }
    [[nodiscard]] TemporalDiagnostics finish()const{
        auto out=out_;
        if(out.transitions){out.mean_luma_delta/=static_cast<double>(out.transitions);out.mean_detail_delta/=static_cast<double>(out.transitions);}
        return out;
    }
};
}
