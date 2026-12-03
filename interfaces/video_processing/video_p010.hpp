#pragma once
#include "video_processing/video_yuv_surface.hpp"
#include "image_processing/high_precision_color.hpp"
#include <cmath>
namespace media {
enum class VideoTransfer { sdr, pq, hlg };
// Deterministic SDR feature proxy. PQ is absolute ST2084; HLG uses a
// fixed 1000-nit reference display and 1.2 system gamma. This is not
// mastering-display tone mapping or an HDR renderer.
inline double hdr_linear(double x,VideoTransfer transfer){
    x=std::clamp(x,0.,1.);
    if(transfer==VideoTransfer::pq){
        constexpr double m1=2610./16384,m2=2523./32,c1=3424./4096,c2=2413./128,c3=2392./128;
        const auto p=std::pow(x,1/m2);
        return 10000*std::pow(std::max(p-c1,0.)/(c2-c3*p),1/m1);
    }
    if(transfer==VideoTransfer::hlg){
        constexpr double a=.17883277,b=.28466892,c=.55991073;
        const auto e=x<=.5?x*x/3:(std::exp((x-c)/a)+b)/12;
        return 1000*std::pow(e,1.2);
    }
    return x;
}
inline std::array<double,3> p010_encoded_rgb(unsigned y,unsigned u,unsigned v,VideoYuvColor color){
    if(y>1023||u>1023||v>1023)throw std::invalid_argument("P010 sample out of range");
    double kr{},kb{};
    switch(color.matrix){
        case VideoYuvMatrix::bt601:kr=.299;kb=.114;break;
        case VideoYuvMatrix::bt709:kr=.2126;kb=.0722;break;
        case VideoYuvMatrix::bt2020:kr=.2627;kb=.0593;break;
        default:throw std::invalid_argument("P010 matrix");
    }
    const auto limited=color.range==VideoYuvRange::limited;
    const auto l=(static_cast<double>(y)-(limited?64:0))/(limited?876:1023);
    const auto cb=(static_cast<double>(u)-512)/(limited?896:1023);
    const auto cr=(static_cast<double>(v)-512)/(limited?896:1023);
    const auto kg=1-kr-kb;
    return {std::clamp(l+2*(1-kr)*cr,0.,1.),
        std::clamp(l-2*kb*(1-kb)*cb/kg-2*kr*(1-kr)*cr/kg,0.,1.),
        std::clamp(l+2*(1-kb)*cb,0.,1.)};
}
inline double hlg_scene(double x){
    constexpr double a=.17883277,b=.28466892,c=.55991073;
    x=std::clamp(x,0.,1.);
    return x<=.5?x*x/3:std::min(1.,(std::exp((x-c)/a)+b)/12);
}
inline std::array<double,3> p010_linear(std::array<double,3> rgb,VideoYuvMatrix matrix,VideoTransfer transfer){
    if(transfer==VideoTransfer::sdr)return rgb;
    if(matrix!=VideoYuvMatrix::bt2020)throw std::invalid_argument("HDR proxy requires BT.2020");
    if(transfer==VideoTransfer::pq){
        // Bounded interpolation avoids three expensive power operations per pixel.
        static const auto lut=[]{
            std::array<double,4097> values{};
            for(std::size_t i=0;i<values.size();++i)values[i]=hdr_linear(static_cast<double>(i)/4096,VideoTransfer::pq);
            return values;
        }();
        for(auto& x:rgb){
            const auto t=std::clamp(x,0.,1.)*4096;
            const auto k=static_cast<std::size_t>(t);
            x=k==4096?lut.back():lut[k]+(lut[k+1]-lut[k])*(t-static_cast<double>(k));
        }
    }else{
        // HLG OOTF scales all channels by scene luminance, not three
        // independent per-channel powers (which would distort chromaticity).
        for(auto& x:rgb)x=hlg_scene(x);
        const auto y=.2627*rgb[0]+.6780*rgb[1]+.0593*rgb[2];
        const auto gain=1000*std::pow(y,.2);
        for(auto& x:rgb)x*=gain;
    }
    return rgb;
}
inline std::array<double,3> p010_review_signal(std::array<double,3> rgb,VideoTransfer transfer){
    if(transfer!=VideoTransfer::sdr){
        rgb=color::tone_map(rgb,9,transfer==VideoTransfer::pq?10000.:1000.,100.,60.);
        rgb=color::convert_to_bt709(rgb,9);
        for(auto& x:rgb)x=color::srgb_signal(std::clamp(x/100.,0.,1.));
    }
    for(auto& v:rgb)v=std::clamp(v,0.,1.);
    return rgb;
}
inline std::array<unsigned,3> p010_encode_proxy(std::array<double,3> rgb,VideoTransfer transfer){
    rgb=p010_review_signal(rgb,transfer);
    std::array<unsigned,3> out{};
    for(unsigned i=0;i<3;++i)out[i]=static_cast<unsigned>(std::lround(rgb[i]*255));
    return out;
}
inline std::array<unsigned,3> p010_proxy(std::array<double,3> rgb,VideoYuvMatrix matrix,VideoTransfer transfer){
    return p010_encode_proxy(p010_linear(rgb,matrix,transfer),transfer);
}
// P010 little endian words, upper 10 bits, same positive pitch on both planes.
// Bin averages retain 10-bit precision and HDR linear-light energy before tone compression.
template<unsigned side=8>
inline std::array<double,side*side*3> video_p010_precise_grid(std::span<const std::byte> bytes,
    std::size_t pitch,const VideoGeometry& geometry,VideoYuvColor color,VideoTransfer transfer){
    const auto checked=video_geometry(geometry.width,geometry.height,geometry.visible);
    const auto w=checked.width,h=checked.height;const auto& r=checked.visible;
    constexpr std::size_t cap=64u*1024u*1024u;
    if((w&1u)||(h&1u)||(pitch&1u)||pitch<2u*w||pitch>cap/(static_cast<std::size_t>(h)+h/2u)||
       bytes.size()!=pitch*(static_cast<std::size_t>(h)+h/2u))throw std::invalid_argument("Invalid P010 extent");
    const auto word=[&](std::size_t i){
        const auto v=std::to_integer<unsigned>(bytes[i])|(std::to_integer<unsigned>(bytes[i+1])<<8);
        if(v&63u)throw std::invalid_argument("Nonzero P010 padding");
        return v>>6;
    };
    static_assert(side==8||side==32||side==96);
    std::array<double,side*side*3> out{};
    for(unsigned gy=0;gy<side;++gy)for(unsigned gx=0;gx<side;++gx){
        const auto x0=r.x+gx*r.width/side,x1=r.x+std::max(gx*r.width/side+1,(gx+1)*r.width/side);
        const auto y0=r.y+gy*r.height/side,y1=r.y+std::max(gy*r.height/side+1,(gy+1)*r.height/side);
        std::array<double,3> sums{};
        for(unsigned y=y0;y<y1;++y)for(unsigned x=x0;x<x1;++x){
            const auto uv=pitch*h+pitch*(y/2u)+2u*(x&~1u);
            const auto rgb=p010_linear(p010_encoded_rgb(word(y*pitch+2u*x),word(uv),word(uv+2),color),color.matrix,transfer);
            for(unsigned c=0;c<3;++c)sums[c]+=rgb[c];
        }
        const auto n=static_cast<double>(x1-x0)*(y1-y0);
        for(auto& v:sums)v/=n;
        const auto rgb=p010_review_signal(sums,transfer);
        for(unsigned c=0;c<3;++c)out[(gy*side+gx)*3+c]=rgb[c];
    }
    return out;
}
template<unsigned side=8,class Sample> inline std::array<double,side*side*3> video_review_grid(const VideoGeometry& geometry,Sample sample){
    const auto& r=video_geometry(geometry.width,geometry.height,geometry.visible).visible;
    std::array<double,side*side*3> out{};
    for(unsigned gy=0;gy<side;++gy)for(unsigned gx=0;gx<side;++gx){
        const auto x0=r.x+gx*r.width/side,x1=r.x+std::max(gx*r.width/side+1,(gx+1)*r.width/side);
        const auto y0=r.y+gy*r.height/side,y1=r.y+std::max(gy*r.height/side+1,(gy+1)*r.height/side);
        std::array<double,3> sum{};
        for(unsigned y=y0;y<y1;++y)for(unsigned x=x0;x<x1;++x){
            const auto p=sample(x,y);
            for(unsigned c=0;c<3;++c){color::unit(p[c]);sum[c]+=p[c];}
        }
        const auto n=static_cast<double>(x1-x0)*(y1-y0);
        for(unsigned c=0;c<3;++c)out[(gy*side+gx)*3+c]=std::clamp(sum[c]/n,0.,1.);
    }
    return out;
}
template<std::size_t N> inline std::array<std::byte,N> video_review_rgb8(const std::array<double,N>& grid){
    std::array<std::byte,N> out{};
    for(std::size_t i=0;i<N;++i)out[i]=static_cast<std::byte>(static_cast<unsigned>(std::lround(grid[i]*255.)));
    return out;
}
template<unsigned side=8> inline std::array<std::byte,side*side*3> video_p010_grid(std::span<const std::byte> bytes,
    std::size_t pitch,const VideoGeometry& geometry,VideoYuvColor color,VideoTransfer transfer){
    return video_review_rgb8(video_p010_precise_grid<side>(bytes,pitch,geometry,color,transfer));
}
}
