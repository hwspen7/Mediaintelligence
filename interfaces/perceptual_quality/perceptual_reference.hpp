#pragma once
#include "image_processing/visual_features.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <vector>
namespace media {
struct ReferenceQuality {
    double mse{},ssim{},gms_mean{},gmsd{};
    std::optional<double> psnr_db{},ms_ssim{};
    std::uint64_t pixels{},ssim_windows{},gradient_windows{};
};
namespace perceptual_reference_detail {
struct ScaleQuality {double ssim{},cs{};std::uint64_t windows{};};
template<class T> inline ScaleQuality gaussian_ssim(std::span<const T> a,std::span<const T> b,
    unsigned w,unsigned h,std::stop_token stop){
    if(w<11||h<11)throw std::invalid_argument("SSIM needs an 11x11 valid window");
    std::array<double,11> kernel{};double norm{};
    for(int k=-5;k<=5;++k){const auto v=std::exp(-static_cast<double>(k*k)/4.5);kernel[static_cast<std::size_t>(k+5)]=v;norm+=v;}
    for(auto& v:kernel)v/=norm;
    using Moments=std::array<double,5>;
    const auto width=static_cast<std::size_t>(w)-10;
    std::array<std::vector<Moments>,11> rows;
    for(auto& row:rows)row.resize(width);
    ScaleQuality q;
    constexpr double c1=.0001,c2=.0009;
    for(unsigned y=0;y<h;++y){
        if(stop.stop_requested())throw Cancelled{};
        auto& row=rows[y%11];
        for(std::size_t x=0;x<width;++x){
            Moments m{};
            for(unsigned k=0;k<11;++k){
                const auto p=static_cast<std::size_t>(y)*w+x+k;
                const double u=a[p],v=b[p],weight=kernel[k];
                m[0]+=weight*u;m[1]+=weight*v;m[2]+=weight*u*u;m[3]+=weight*v*v;m[4]+=weight*u*v;
            }
            row[x]=m;
        }
        if(y<10)continue;
        for(std::size_t x=0;x<width;++x){
            Moments m{};
            for(unsigned k=0;k<11;++k)
                for(unsigned j=0;j<5;++j)m[j]+=kernel[k]*rows[(y-10+k)%11][x][j];
            const auto vx=std::max(0.,m[2]-m[0]*m[0]),vy=std::max(0.,m[3]-m[1]*m[1]);
            const auto cov=m[4]-m[0]*m[1];
            const auto cs=std::clamp((2*cov+c2)/(vx+vy+c2),-1.,1.);
            const auto l=(2*m[0]*m[1]+c1)/(m[0]*m[0]+m[1]*m[1]+c1);
            q.ssim+=std::clamp(l*cs,-1.,1.);q.cs+=cs;++q.windows;
        }
    }
    q.ssim/=static_cast<double>(q.windows);q.cs/=static_cast<double>(q.windows);
    return q;
}
// Area downsample with replicated last row/column on odd dimensions.
template<class T> inline std::vector<T> half(std::span<const T> values,unsigned w,unsigned h,std::stop_token stop){
    const unsigned nw=(w+1)/2,nh=(h+1)/2;
    std::vector<T> out(static_cast<std::size_t>(nw)*nh);
    for(unsigned y=0;y<nh;++y){
        if(stop.stop_requested())throw Cancelled{};
        for(unsigned x=0;x<nw;++x){
            const auto x1=std::min(2*x+1,w-1),y1=std::min(2*y+1,h-1);
            out[static_cast<std::size_t>(y)*nw+x]=.25f*(values[static_cast<std::size_t>(2*y)*w+2*x]+
                values[static_cast<std::size_t>(2*y)*w+x1]+values[static_cast<std::size_t>(y1)*w+2*x]+
                values[static_cast<std::size_t>(y1)*w+x1]);
        }
    }
    return out;
}
template<class T> inline double gradient(std::span<const T> v,unsigned w,unsigned x,unsigned y){
    const auto p=[&](unsigned i,unsigned j){return static_cast<double>(v[static_cast<std::size_t>(j)*w+i]);};
    double gx{},gy{};
    for(unsigned k=0;k<3;++k){
        gx+=p(x+1,y-1+k)-p(x-1,y-1+k);
        gy+=p(x-1+k,y+1)-p(x-1+k,y-1);
    }
    return std::hypot(gx/3,gy/3);
}
}
// Full-reference luminance metrics. Identical geometry and registration
// required. SSIM: Wang et al. (2004), Gaussian sigma 1.5, population
// moments, valid windows. Five-scale MS-SSIM uses published weights.
// GMSD: Xue et al. (2014), 2x box downsample and normalized Prewitt,
// valid interior variant. Neither metric alone determines which is pristine.
template<class T> inline ReferenceQuality compare_luma_quality_impl(std::span<const T> a,std::span<const T> b,
    unsigned w,unsigned h,std::stop_token stop={}){
    const auto n=static_cast<std::size_t>(w)*h;
    if(w<11||h<11||!valid_analysis_geometry(w,h)||a.size()!=n||b.size()!=n)
        throw std::invalid_argument("Incompatible reference extent");
    ReferenceQuality q;q.pixels=n;
    for(std::size_t i=0;i<n;++i){
        if((i&4095u)==0&&stop.stop_requested())throw Cancelled{};
        const double u=a[i],v=b[i];
        if(!std::isfinite(u)||!std::isfinite(v)||u<0||u>1||v<0||v>1)throw std::invalid_argument("Invalid reference luma");
        const auto d=u-v;q.mse+=d*d;
    }
    q.mse/=static_cast<double>(n);
    if(q.mse>0)q.psnr_db=-10*std::log10(q.mse);
    const auto first=perceptual_reference_detail::gaussian_ssim(a,b,w,h,stop);
    q.ssim=first.ssim;q.ssim_windows=first.windows;
    auto aa=perceptual_reference_detail::half(a,w,h,stop),bb=perceptual_reference_detail::half(b,w,h,stop);
    unsigned nw=(w+1)/2,nh=(h+1)/2;
    double second{};
    constexpr double constant=170./65025;
    for(unsigned y=1;y+1<nh;++y){
        if(stop.stop_requested())throw Cancelled{};
        for(unsigned x=1;x+1<nw;++x){
            const auto u=perceptual_reference_detail::gradient(std::span<const T>(aa),nw,x,y);
            const auto v=perceptual_reference_detail::gradient(std::span<const T>(bb),nw,x,y);
            const auto g=(2*u*v+constant)/(u*u+v*v+constant);
            q.gms_mean+=g;second+=g*g;++q.gradient_windows;
        }
    }
    q.gms_mean/=static_cast<double>(q.gradient_windows);
    q.gmsd=std::sqrt(std::max(0.,second/static_cast<double>(q.gradient_windows)-q.gms_mean*q.gms_mean));
    if(w>=176&&h>=176){
        constexpr std::array weights{.0448,.2856,.3001,.2363,.1333};
        double product=std::pow(std::max(0.,first.cs),weights[0]);
        for(unsigned scale=1;scale<5;++scale){
            const auto s=perceptual_reference_detail::gaussian_ssim(std::span<const T>(aa),std::span<const T>(bb),nw,nh,stop);
            product*=std::pow(std::max(0.,scale==4?s.ssim:s.cs),weights[scale]);
            if(scale<4){
                aa=perceptual_reference_detail::half(std::span<const T>(aa),nw,nh,stop);
                bb=perceptual_reference_detail::half(std::span<const T>(bb),nw,nh,stop);
                nw=(nw+1)/2;nh=(nh+1)/2;
            }
        }
        q.ms_ssim=std::clamp(product,0.,1.);
    }
    return q;
}
inline ReferenceQuality compare_luma_quality(std::span<const float> a,std::span<const float> b,
    unsigned w,unsigned h,std::stop_token stop={}){
    return compare_luma_quality_impl(a,b,w,h,stop);
}
inline ReferenceQuality compare_luma_quality64(std::span<const double> a,std::span<const double> b,
    unsigned w,unsigned h,std::stop_token stop={}){
    return compare_luma_quality_impl(a,b,w,h,stop);
}
inline std::vector<double> reference_luma64(RgbView image){
    validate_review_rgb(image);
    std::vector<double> out(image.pixels.size()/3);
    for(std::size_t i=0;i<out.size();++i)out[i]=review_luma(image,i*3);
    return out;
}
inline std::vector<float> reference_luma(RgbView image){
    validate_review_rgb(image);
    std::vector<float> out(image.pixels.size()/3);
    for(std::size_t i=0;i<out.size();++i){
        const auto p=i*3;
        out[i]=static_cast<float>(review_luma(image,p));
    }
    return out;
}
}
