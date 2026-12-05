#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
namespace media {
inline constexpr unsigned audio_channel_limit=8;
// Bounded floating-point overshoot policy, not a saturation operation.
inline constexpr double audio_float_amplitude_limit=16.;
struct ChannelQuality {
    double rms{},peak{},dc{},difference_rms{},quiet_fraction{},clipped_fraction{},block_rms_min{},block_rms_max{};
};
struct ChannelQualityEvidence {
    std::array<ChannelQuality,audio_channel_limit> channel{};
    std::array<double,audio_channel_limit*audio_channel_limit> correlation{};
    double downmix_rms{},cancellation_ratio{};
    std::uint64_t frames{};
    unsigned channels{};
};
class ChannelQualityBuilder {
    struct Accum{
        double sum{},square{},peak{},difference{},previous{},block_square{},minimum=1.,maximum{};
        std::uint64_t quiet{},clipped{};
    };
    unsigned channels_,block_length_,block_count_{};
    double amplitude_limit_;
    std::uint64_t frames_{};
    std::array<Accum,audio_channel_limit> acc_{};
    std::array<double,audio_channel_limit*audio_channel_limit> cross_{};
    double mono_square_{};
    void finish_block(){
        if(!block_count_)return;
        for(unsigned j=0;j<channels_;++j){
            auto& a=acc_[j];
            const auto rms=std::sqrt(a.block_square/block_count_);
            a.minimum=std::min(a.minimum,rms);a.maximum=std::max(a.maximum,rms);a.block_square=0;
        }
        block_count_=0;
    }
public:
    ChannelQualityBuilder(unsigned rate,unsigned channels,double amplitude_limit=1.):
        channels_(channels),block_length_(rate/5),amplitude_limit_(amplitude_limit){
        if(rate<8000||rate>192000||!channels||channels>audio_channel_limit||
            (amplitude_limit!=1.&&amplitude_limit!=audio_float_amplitude_limit))
            throw std::invalid_argument("Invalid channel diagnostics extent");
        for(auto& accumulator:acc_)accumulator.minimum=amplitude_limit_;
    }
    void append(const std::array<double,audio_channel_limit>& values){
        for(unsigned j=0;j<channels_;++j)
            if(!std::isfinite(values[j])||std::abs(values[j])>amplitude_limit_)throw std::invalid_argument("Invalid PCM channel");
        double mono{};
        for(unsigned j=0;j<channels_;++j){
            const auto v=values[j];
            auto& a=acc_[j];a.sum+=v;a.square+=v*v;a.block_square+=v*v;mono+=v;
            a.peak=std::max(a.peak,std::abs(v));a.quiet+=static_cast<unsigned>(std::abs(v)<.001);
            a.clipped+=static_cast<unsigned>(std::abs(v)>=32760./32768.);
            if(frames_)a.difference+=(v-a.previous)*(v-a.previous);
            a.previous=v;
            for(unsigned k=0;k<=j;++k)cross_[j*audio_channel_limit+k]+=v*values[k];
        }
        mono/=channels_;mono_square_+=mono*mono;++frames_;
        if(++block_count_==block_length_)finish_block();
    }
    ChannelQualityEvidence finish(){
        if(!frames_)throw std::runtime_error("No channel evidence");
        finish_block();ChannelQualityEvidence result;result.channels=channels_;result.frames=frames_;
        const auto n=static_cast<double>(frames_);double mean_square{};
        for(unsigned j=0;j<channels_;++j){
            const auto& a=acc_[j];mean_square+=a.square/n/channels_;
            result.channel[j]={std::sqrt(a.square/n),a.peak,a.sum/n,
                frames_>1?std::sqrt(a.difference/(n-1)):0.,static_cast<double>(a.quiet)/n,
                static_cast<double>(a.clipped)/n,a.minimum,a.maximum};
            for(unsigned k=0;k<=j;++k){
                const auto& b=acc_[k];
                const auto vx=std::max(0.,a.square-a.sum*a.sum/n),vy=std::max(0.,b.square-b.sum*b.sum/n);
                const auto corr=vx>1e-12&&vy>1e-12?std::clamp((cross_[j*audio_channel_limit+k]-a.sum*b.sum/n)/std::sqrt(vx*vy),-1.,1.):0.;
                result.correlation[j*audio_channel_limit+k]=corr;result.correlation[k*audio_channel_limit+j]=corr;
            }
        }
        result.downmix_rms=std::sqrt(mono_square_/n);
        result.cancellation_ratio=mean_square>0?std::clamp(result.downmix_rms/std::sqrt(mean_square),0.,1.):0.;
        return result;
    }
};
}
