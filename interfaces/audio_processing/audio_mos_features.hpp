#pragma once
#include "perceptual_quality/quality_analysis.hpp"
#include <array>
#include <optional>
#include <cmath>
#include <algorithm>
#include <limits>
namespace media {
// Same 24-feature schema as audio_mos_calibration.py. Derive the spectral
// observations from the existing authenticated native decode, not a second codec.
inline std::optional<std::array<double,24>> audio_mos_features(const AudioObservation& a){
    const auto q=analyze_audio(a);const auto& c=a.channel_quality;
    if(q.seconds<2||q.rate<8000||q.rate>192000||!q.channels||q.channels>8||c.channels!=q.channels||!c.frames||a.frames.empty())return {};
    double sum_rms=0,min_rms=std::numeric_limits<double>::infinity(),max_peak=0,max_dc=0,sum_diff=0,max_clip=0,sum_quiet=0,sum_range=0,cross=0;
    unsigned cross_count=0;
    for(unsigned j=0;j<q.channels;++j){
        const auto& v=c.channel[j];sum_rms+=v.rms;min_rms=std::min(min_rms,v.rms);max_peak=std::max(max_peak,v.peak);
        max_dc=std::max(max_dc,std::abs(v.dc));sum_diff+=v.difference_rms;max_clip=std::max(max_clip,v.clipped_fraction);
        sum_quiet+=v.quiet_fraction;sum_range+=v.block_rms_max-v.block_rms_min;
        for(unsigned k=j+1;k<q.channels;++k){cross+=std::abs(c.correlation[j*audio_channel_limit+k]);++cross_count;}
    }
    double centroid=0,spread=0,entropy=0,flux=0,low=0,upper=0;std::size_t active=0,adjacent=0,peak_changes=0;
    const AudioFrame* prev=nullptr;
    for(const auto& f:a.frames){
        if(!f.informative||!f.peak){prev=nullptr;continue;}
        double energy=0,center=0;
        for(unsigned j=0;j<audio_bands;++j){const double v=f.bands[j];energy+=v*v;}
        if(!(energy>0))return {};
        std::array<double,audio_bands> distribution{};
        for(unsigned j=0;j<audio_bands;++j){const double v=f.bands[j];distribution[j]=v*v/energy;center+=distribution[j]*(j+.5)/audio_bands;}
        double variance=0,h=0;
        for(unsigned j=0;j<audio_bands;++j){
            const double p=distribution[j],d=(j+.5)/audio_bands-center;variance+=p*d*d;
            h-=p*std::log(std::max(p,1e-15));if(j<4)low+=p;if(j>=16)upper+=p;
        }
        ++active;centroid+=center;spread+=std::sqrt(variance);entropy+=h/std::log(32.);
        if(prev){
            double d=0;for(unsigned j=0;j<audio_bands;++j){const double x=(static_cast<double>(f.bands[j])-prev->bands[j])/255.;d+=x*x;}
            flux+=std::sqrt(d);++adjacent;if(std::abs(static_cast<int>(f.peak)-static_cast<int>(prev->peak))>2)++peak_changes;
        }
        prev=&f;
    }
    if(active<64||adjacent<32||static_cast<double>(active)/static_cast<double>(a.frames.size())<.1)return {};
    const auto n=static_cast<double>(q.channels),frames=static_cast<double>(active),pairs=static_cast<double>(adjacent);
    std::array<double,24> result{std::log(static_cast<double>(q.rate)),n,std::log1p(q.seconds),q.rms,q.peak,q.clipped_fraction,q.informative_fraction,
        sum_rms/n,min_rms,max_peak,max_dc,sum_diff/n,max_clip,sum_quiet/n,sum_range/n,c.cancellation_ratio,
        cross_count?cross/static_cast<double>(cross_count):0.,centroid/frames,spread/frames,entropy/frames,flux/pairs,static_cast<double>(peak_changes)/pairs,low/frames,upper/frames};
    if(std::any_of(result.begin(),result.end(),[](double v){return !std::isfinite(v)||v<0||v>100;}))return {};
    return result;
}
}
