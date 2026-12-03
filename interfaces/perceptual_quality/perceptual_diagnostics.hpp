#pragma once
#include "image_processing/visual_features.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
namespace media {
struct PerceptualDiagnostics {
    double blur{},blur_support{},noise_mad{},weak_grid{},grid_support{},ringing{};
    std::uint64_t noise_samples{};
};
// Crété-Roffet reblur metric (9-tap separable box, first differences,
// valid interior). Weak-grid and ringing are diagnostic features, not
// proof of codec damage. Flat/low-information images are not ranked.
template<class Pixel>
PerceptualDiagnostics perceptual_diagnostics(unsigned w,unsigned h,Pixel at,std::stop_token stop={}){
    if(!valid_analysis_geometry(w,h))throw std::invalid_argument("Invalid perceptual extent");
    PerceptualDiagnostics out;
    std::array<double,2> variation{},removed{};
    std::array<std::uint64_t,2> gradient_count{};
    struct Phase {double excess{};std::uint64_t eligible{},weak{};};
    std::array<std::array<Phase,16>,2> phases{};
    std::array<std::uint64_t,256> noise_hist{};
    std::uint64_t ring_count{},ring_support{};
    for(unsigned y=0;y<h;++y){
        if(stop.stop_requested())throw Cancelled{};
        for(unsigned x=0;x<w;++x){
            const double c=at(x,y);
            if(!std::isfinite(c)||c<0||c>1)throw std::invalid_argument("Invalid perceptual pixel");
            for(unsigned axis=0;axis<2;++axis){
                const unsigned pos=axis==0?x:y,extent=axis==0?w:h;
                const auto get=[&](unsigned p){return axis==0?at(p,y):at(x,p);};
                if(pos>=5&&pos+4<extent){
                    const auto before=std::abs(c-get(pos-1));
                    // Difference of adjacent 9-point averages equals
                    // the two entering/leaving endpoints divided by nine.
                    const auto after=std::abs(get(pos+4)-get(pos-5))/9.;
                    variation[axis]+=before;
                    removed[axis]+=std::max(0.,before-after);
                    ++gradient_count[axis];
                }
                if(pos>=2&&pos+1<extent){
                    const auto jump=std::abs(c-get(pos-1));
                    const auto side=(std::abs(get(pos-1)-get(pos-2))+std::abs(get(pos+1)-c))/2;
                    auto& phase=phases[axis][pos%16];
                    if(jump<=.14&&side<=.035){
                        ++phase.eligible;
                        const auto excess=std::max(0.,jump-2*side-.008);
                        if(excess>0){phase.excess+=excess;++phase.weak;}
                    }
                    // Opposite-polarity small overshoots adjacent to a
                    // strong edge. Natural textured edges can also respond.
                    const auto d=c-get(pos-1),l=get(pos-1)-get(pos-2),r=get(pos+1)-c;
                    if(std::abs(d)>=.15){
                        ++ring_support;
                        if((d*l<0&&std::abs(l)>.008&&std::abs(l)<.25*std::abs(d))||
                           (d*r<0&&std::abs(r)>.008&&std::abs(r)<.25*std::abs(d)))++ring_count;
                    }
                }
            }
            if(x+1<w&&y+1<h){
                const auto b=at(x+1,y),d=at(x,y+1),e=at(x+1,y+1);
                // Unit-energy Haar HH coefficient on low directional
                // contrast neighborhoods, robust median absolute deviation.
                if(std::abs(c+d-b-e)<.12&&std::abs(c+b-d-e)<.12){
                    const auto coeff=std::clamp(std::abs(c-b-d+e)/2,0.,1.);
                    const auto bin=static_cast<std::size_t>(std::lround(coeff*255));
                    ++noise_hist[bin];++out.noise_samples;
                }
            }
        }
    }
    for(unsigned axis=0;axis<2;++axis)if(gradient_count[axis]){
        const auto support=variation[axis]/static_cast<double>(gradient_count[axis]);
        if(support>=.002&&variation[axis]>0){
            out.blur=std::max(out.blur,std::clamp(1-removed[axis]/variation[axis],0.,1.));
            out.blur_support=std::max(out.blur_support,support);
        }
    }
    if(out.noise_samples){
        std::uint64_t accum{};
        for(std::size_t i=0;i<noise_hist.size();++i){
            accum+=noise_hist[i];
            if(accum>=(out.noise_samples+1)/2){
                out.noise_mad=std::clamp(static_cast<double>(i)/(255*.67448975),0.,1.);break;
            }
        }
    }
    // Test all phases at 8 and 16 px so cropped/re-encoded files need not
    // align to the displayed origin. Require broad eligible support and
    // repeated weak discontinuities rather than one high contrast edge.
    for(const auto& axis:phases)for(unsigned period:{8u,16u}){
        std::array<Phase,16> pooled{};
        Phase total;
        for(unsigned i=0;i<16;++i){
            auto& p=pooled[i%period];p.excess+=axis[i].excess;p.eligible+=axis[i].eligible;p.weak+=axis[i].weak;
            total.excess+=axis[i].excess;total.eligible+=axis[i].eligible;total.weak+=axis[i].weak;
        }
        for(unsigned i=0;i<period;++i){
            const auto& p=pooled[i];
            if(p.eligible<64||p.weak<16||total.eligible<=p.eligible)continue;
            const auto strength=p.excess/static_cast<double>(p.eligible);
            const auto base=(total.excess-p.excess)/static_cast<double>(total.eligible-p.eligible);
            const auto support=static_cast<double>(p.weak)/static_cast<double>(p.eligible);
            const auto score=std::clamp((strength-base)/.06,0.,1.)*std::min(1.,support*4);
            if(score>out.weak_grid){out.weak_grid=score;out.grid_support=support;}
        }
    }
    if(ring_support>=16)out.ringing=static_cast<double>(ring_count)/static_cast<double>(ring_support);
    return out;
}
}
