#pragma once
#include "perceptual_quality/native_tiff_statistics.hpp"
#include "image_processing/visual_features.hpp"
#include "image_processing/high_precision_color.hpp"
#include <type_traits>

namespace media {
enum class ProjectionPolicy { integer_sample_space, floating_linear_review };
inline std::pair<unsigned,unsigned> projected_dimensions(const native_tiff::Page& p){
    return p.orientation>=5?std::pair{p.height,p.width}:std::pair{p.width,p.height};
}
inline std::pair<unsigned,unsigned> projected_position(const native_tiff::Page& p,unsigned x,unsigned y){
    switch(p.orientation){
    case 1:return {x,y};
    case 2:return {p.width-1-x,y};
    case 3:return {p.width-1-x,p.height-1-y};
    case 4:return {x,p.height-1-y};
    case 5:return {y,x};
    case 6:return {p.height-1-y,x};
    case 7:return {p.height-1-y,p.width-1-x};
    case 8:return {y,p.width-1-x};
    default:throw std::runtime_error("Invalid projection orientation");
    }
}
inline double normalized_integer(double value,const native_tiff::Page& p){
    if(p.sample_format==1)return value/(std::ldexp(1.,static_cast<int>(p.bits))-1.);
    if(p.sample_format==2){
        const auto half=std::ldexp(1.,static_cast<int>(p.bits)-1);
        return (value+half)/(2.*half-1.);
    }
    throw std::runtime_error("Not an integer sample domain");
}
inline std::byte review_quantize(double v){
    if(!std::isfinite(v))throw std::runtime_error("Nonfinite display sample");
    return static_cast<std::byte>(static_cast<unsigned>(std::lround(std::clamp(v,0.,1.)*255.)));
}
// Fixed exposure, ratio-preserving soft shoulder; no per-file min/max
// normalization. It is a review projection, not ICC or native HDR evidence.
inline std::array<double,3> project_linear_review(std::array<double,3> color){
    for(auto& v:color){if(!std::isfinite(v))throw std::runtime_error("Nonfinite linear sample");v=std::max(0.,v);}
    const auto max=*std::max_element(color.begin(),color.end());
    // Use a stable ratio even for finite values close to DBL_MAX.
    const auto scale=max>1.?1./(1.+max):1./2.;
    for(auto& v:color){
        v*=scale;
        v=v<=.0031308?12.92*v:1.055*std::pow(v,1./2.4)-.055;
    }
    return color;
}
template<class Sink>void visit_typed_colors(const native_tiff::BlockView& block,Sink&& sink){
    using namespace native_tiff;
    const auto& p=block.page;const auto& r=block.region;
    const auto [w,h]=projected_dimensions(p);
    if(!valid_analysis_geometry(w,h)||
        !p.orientation||p.orientation>8||p.channels>8||p.channels<(p.photometric==2?3u:1u)||
        (p.photometric!=0&&p.photometric!=1&&p.photometric!=2)||
        !r.width||!r.height||r.x>=p.width||r.y>=p.height||r.width>p.width-r.x||r.height>p.height-r.y||
        block.samples.size()!=multiply(multiply(r.width,r.height),p.channels*(p.bits/8)))
        throw std::runtime_error("Invalid typed projection geometry");
    const unsigned colors=p.photometric==2?3u:1u;
    unsigned alpha=8;bool associated=false;
    if(p.extra_count>p.channels-colors)throw std::runtime_error("Invalid extra sample geometry");
    for(unsigned i=0;i<p.extra_count;++i){
        if(!p.extra[i])continue;
        if(alpha!=8||p.extra[i]>2)throw std::runtime_error("Ambiguous alpha projection");
        alpha=colors+i;associated=p.extra[i]==1;
    }
    const auto read=[&](std::size_t i,unsigned channel){
        return sample_value(block.samples.subspan((i*p.channels+channel)*(p.bits/8),p.bits/8),p);
    };
    for(unsigned y=0;y<r.height;++y)for(unsigned x=0;x<r.width;++x){
        const auto i=static_cast<std::size_t>(y)*r.width+x;
        auto a=alpha==8?1.:read(i,alpha);
        if(alpha!=8&&p.sample_format!=3)a=normalized_integer(a,p);
        if(!std::isfinite(a)||a<0||a>1)throw std::runtime_error("Invalid alpha sample");
        std::array<double,3> color{};
        for(unsigned c=0;c<3;++c){
            auto v=read(i,colors==1?0:c);
            if(p.sample_format!=3)v=normalized_integer(v,p);
            if(p.photometric==0)v=1.-v;
            if(associated)v=a>0?v/a:0.;
            color[c]=v;
        }
        if(p.sample_format==3&&p.color_domain==ColorDomain::native)color=project_linear_review(color);
        const auto [dx,dy]=projected_position(p,r.x+x,r.y+y);
        for(auto& v:color)v=p.color_domain==ColorDomain::native?std::clamp(v*a+1.-a,0.,1.):media::color::composite_srgb(v,a);
        if constexpr(std::is_invocable_v<Sink,unsigned,unsigned,const std::array<double,3>&,double>)sink(dx,dy,color,a);
        else sink(dx,dy,color);
    }
}
inline void project_typed_block(const native_tiff::BlockView& block,std::span<std::byte> rgb){
    const auto [w,h]=projected_dimensions(block.page);
    if(rgb.size()!=static_cast<std::uint64_t>(w)*h*3)throw std::runtime_error("Invalid typed RGB extent");
    visit_typed_colors(block,[&](unsigned x,unsigned y,const std::array<double,3>& color){
        for(unsigned c=0;c<3;++c)rgb[(static_cast<std::size_t>(y)*w+x)*3+c]=review_quantize(color[c]);
    });
}
}
