#pragma once
#include "image_processing/image_detail.hpp"
#include "audio_processing/audio_fingerprint.hpp"
#include "perceptual_quality/perceptual_diagnostics.hpp"
namespace media {
struct PixelQuality {
    double mean_luma{},luma_stddev{},laplacian_energy{},edge_energy{},flat_noise{},block_ratio{},clipped_fraction{};
    std::uint64_t pixels{},noise_samples{},block_samples{};
    PerceptualDiagnostics perceptual{};
};
namespace quality_detail {
template<class Sample> PixelQuality analyze(unsigned w,unsigned h,Sample at,std::stop_token stop){
    if(!valid_analysis_geometry(w,h))throw std::invalid_argument("Invalid quality extent");
    PixelQuality q;
    q.pixels=static_cast<std::uint64_t>(w)*h;
    double sum{},sq{},clip{},lap{},edge{},noise{},block{},interior{};
    std::uint64_t local{},internal{};
    for(unsigned y=0;y<h;++y){
        if(stop.stop_requested())throw Cancelled{};
        for(unsigned x=0;x<w;++x){
            const double c=at(x,y);
            if(!std::isfinite(c)||c<0||c>1)throw std::invalid_argument("Invalid quality sample");
            sum+=c;sq+=c*c;clip+=(c<=.01||c>=.99)?1.:0.;
            if(x&&y&&x+1<w&&y+1<h){
                const auto l=at(x-1,y),r=at(x+1,y),u=at(x,y-1),d=at(x,y+1);
                const auto high=4*c-l-r-u-d;
                lap+=high*high;
                edge+=(r-l)*(r-l)+(d-u)*(d-u);++local;
                // Restrict high-pass noise proxy to low-gradient neighborhoods.
                if(std::abs(r-l)+std::abs(d-u)<.035){noise+=std::abs(high);++q.noise_samples;}
            }
            if(x){
                const auto delta=std::abs(c-at(x-1,y));
                if(x%8==0){block+=delta;++q.block_samples;}else{interior+=delta;++internal;}
            }
            if(y){
                const auto delta=std::abs(c-at(x,y-1));
                if(y%8==0){block+=delta;++q.block_samples;}else{interior+=delta;++internal;}
            }
        }
    }
    const auto n=static_cast<double>(q.pixels);
    q.mean_luma=sum/n;q.luma_stddev=std::sqrt(std::max(0.,sq/n-q.mean_luma*q.mean_luma));
    q.clipped_fraction=clip/n;
    if(local){q.laplacian_energy=lap/static_cast<double>(local);q.edge_energy=edge/static_cast<double>(local);}
    if(q.noise_samples)q.flat_noise=noise/static_cast<double>(q.noise_samples);
    if(q.block_samples&&internal)q.block_ratio=(block/static_cast<double>(q.block_samples)+1e-6)/
        (interior/static_cast<double>(internal)+1e-6);
    q.perceptual=perceptual_diagnostics(w,h,at,stop);
    return q;
}
}
inline PixelQuality analyze_pixels(RgbView image,std::stop_token stop={}){
    if(static_cast<std::uint64_t>(image.width)*image.height*3!=image.pixels.size()||image.pixels.size()>rgb_analysis_bytes)
        throw std::invalid_argument("Invalid RGB quality extent");
    return quality_detail::analyze(image.width,image.height,[&](unsigned x,unsigned y){
        const auto i=(static_cast<std::size_t>(y)*image.width+x)*3;
        return (77.*std::to_integer<unsigned>(image.pixels[i])+150.*std::to_integer<unsigned>(image.pixels[i+1])+
            29.*std::to_integer<unsigned>(image.pixels[i+2]))/(256*255);
    },stop);
}
// Native visible-pixel area pyramid. Reduced scales are independent
// measurements, not resized 32x32 thumbnails. Preserve odd edge blocks.
struct ScaleDiagnostics {
    double blur{},blur_support{},noise{},weak_grid{},ringing{},edge{};
    std::uint64_t noise_samples{};
};
using QualityPyramid=std::array<ScaleDiagnostics,2>;
template<class Sample> inline QualityPyramid analyze_quality_pyramid(unsigned w,unsigned h,Sample at,std::stop_token stop={}){
    if(!valid_analysis_geometry(w,h))throw std::invalid_argument("Invalid quality pyramid extent");
    QualityPyramid result{};
    for(unsigned k=0;k<2;++k){
        const auto factor=2u<<k,nw=(w+factor-1)/factor,nh=(h+factor-1)/factor;
        std::vector<float> plane(static_cast<std::size_t>(nw)*nh);
        for(unsigned y=0;y<nh;++y){
            if(stop.stop_requested())throw Cancelled{};
            for(unsigned x=0;x<nw;++x){
                const auto x1=std::min(w,(x+1)*factor),y1=std::min(h,(y+1)*factor);
                double sum{};unsigned count{};
                for(unsigned yy=y*factor;yy<y1;++yy)for(unsigned xx=x*factor;xx<x1;++xx){
                    const double value=at(xx,yy);
                    if(!std::isfinite(value)||value<0||value>1)throw std::invalid_argument("Invalid pyramid pixel");
                    sum+=value;++count;
                }
                plane[static_cast<std::size_t>(y)*nw+x]=static_cast<float>(sum/count);
            }
        }
        const auto q=quality_detail::analyze(nw,nh,[&](unsigned x,unsigned y){
            return static_cast<double>(plane[static_cast<std::size_t>(y)*nw+x]);
        },stop);
        const auto& p=q.perceptual;
        result[k]={p.blur,p.blur_support,p.noise_mad,p.weak_grid,p.ringing,q.edge_energy,p.noise_samples};
    }
    return result;
}
inline QualityPyramid analyze_image_pyramid(RgbView image,std::stop_token stop={}){
    if(static_cast<std::uint64_t>(image.width)*image.height*3!=image.pixels.size()||image.pixels.size()>rgb_analysis_bytes)
        throw std::invalid_argument("Invalid RGB pyramid extent");
    return analyze_quality_pyramid(image.width,image.height,[&](unsigned x,unsigned y){
        const auto i=(static_cast<std::size_t>(y)*image.width+x)*3;
        return (77.*std::to_integer<unsigned>(image.pixels[i])+150.*std::to_integer<unsigned>(image.pixels[i+1])+
            29.*std::to_integer<unsigned>(image.pixels[i+2]))/(256*255);
    },stop);
}
inline PixelQuality analyze_thumbnail(const ImageDetail& detail){
    return quality_detail::analyze(32,32,[&](unsigned x,unsigned y){return static_cast<double>(detail.luma[y*32+x]);},{});
}
// A bounded diagnostic, not a calibrated perceptual impairment score.
// Preserve raw ratio for backwards compatibility. A natural periodic
// edge can also cause a large value; do not infer JPEG damage from it.
inline double normalized_block_excess(double ratio){
    if(!std::isfinite(ratio)||ratio<0)throw std::invalid_argument("Invalid block ratio");
    return ratio<=1?0.:1.-2./(ratio+1.);
}
struct AudioQuality{double seconds{},informative_fraction{};unsigned rate{},channels{};double rms{},peak{},clipped_fraction{};};
inline AudioQuality analyze_audio(const AudioObservation& audio){
    if(!audio.source_rate||!audio.channels||audio.frames.empty())throw std::invalid_argument("Invalid audio quality input");
    const auto informative=std::count_if(audio.frames.begin(),audio.frames.end(),[](const auto& f){return f.informative;});
    return {static_cast<double>(audio.input_frames)/audio.source_rate,
        static_cast<double>(informative)/static_cast<double>(audio.frames.size()),audio.source_rate,audio.channels,
        audio.rms,audio.peak_amplitude,audio.total_samples?static_cast<double>(audio.clipped_samples)/static_cast<double>(audio.total_samples):0.};
}
}
