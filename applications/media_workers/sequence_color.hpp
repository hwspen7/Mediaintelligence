#pragma once
#include "image_processing/image_sequence_ipc.hpp"
#include "image_processing/high_precision_color.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "color_management/lcms_transform.hpp"
#endif
namespace media_worker::sequence_color {
using namespace media::sequence;
inline std::uint16_t encode(double x){
    if(!std::isfinite(x))throw std::runtime_error("Nonfinite sequence color");
    return static_cast<std::uint16_t>(std::lround(std::clamp(x,0.,1.)*65535.));
}
inline std::vector<Pixel> icc(std::span<const Pixel> p,std::span<const std::byte> profile){
#ifdef MEDIA_PROFESSIONAL_CODECS
    const auto info=media::color::validate_icc(profile);
    const bool gray=media::color::signature_is(info.color_space,"GRAY");
    if(!gray&&!media::color::signature_is(info.color_space,"RGB "))throw std::runtime_error("Sequence ICC model");
    const unsigned channels=gray?1u:3u;
    media::color::LcmsTransform transform(profile,gray?media::color::Model::gray:media::color::Model::rgb);
    std::vector<Pixel> result(p.begin(),p.end());
    std::vector<std::uint16_t> input(4096*channels);
    std::vector<double> output(4096*3);
    for(std::size_t at=0;at<p.size();){
        const auto n=std::min<std::size_t>(4096,p.size()-at);
        for(std::size_t i=0;i<n;++i){
            const auto& q=p[at+i];input[i*channels]=q.r;
            if(gray){if(q.r!=q.g||q.r!=q.b)throw std::runtime_error("Sequence gray ICC channel mismatch");}
            else{input[i*3+1]=q.g;input[i*3+2]=q.b;}
        }
        transform.convert(std::span<const std::uint16_t>(input).first(n*channels),std::span(output).first(n*3));
        for(std::size_t i=0;i<n;++i)result[at+i]={encode(output[i*3]),encode(output[i*3+1]),encode(output[i*3+2]),p[at+i].a};
        at+=n;
    }
    return result;
#else
    static_cast<void>(p);static_cast<void>(profile);
    throw std::runtime_error("Sequence ICC requires professional color engine");
#endif
}
inline void nclx(std::span<Pixel> pixels,media::color::Nclx spec){
    for(auto& p:pixels){
        const auto rgb=media::color::nclx_review_rgb({p.r/65535.,p.g/65535.,p.b/65535.},spec);
        p.r=encode(rgb[0]);p.g=encode(rgb[1]);p.b=encode(rgb[2]);
    }
}
}
