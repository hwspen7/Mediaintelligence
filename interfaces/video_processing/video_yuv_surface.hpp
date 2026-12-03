#pragma once
#include "video_processing/video_geometry.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
namespace media {
enum class VideoYuvMatrix { bt601, bt709, bt2020 };
enum class VideoYuvRange { limited, full };
struct VideoYuvColor { VideoYuvMatrix matrix; VideoYuvRange range; };
// Coefficients in fixed-point Q14. Convert each pixel before bin averaging,
// because clipping and range expansion are nonlinear at the endpoints.
inline std::array<unsigned,3> video_yuv_rgb(unsigned y,unsigned u,unsigned v,VideoYuvColor color){
    if(y>255||u>255||v>255)throw std::invalid_argument("Invalid 8-bit YUV sample");
    int kr{},kg_u{},kg_v{},kb{};
    switch(color.matrix){
        case VideoYuvMatrix::bt601: kr=22970;kg_u=5638;kg_v=11700;kb=29032;break;
        case VideoYuvMatrix::bt709: kr=25802;kg_u=3069;kg_v=7670;kb=30402;break;
        case VideoYuvMatrix::bt2020:kr=24160;kg_u=2696;kg_v=9361;kb=30825;break;
        default:throw std::invalid_argument("Unsupported YUV matrix");
    }
    const auto yy=static_cast<int>(y),uu=static_cast<int>(u)-128,vv=static_cast<int>(v)-128;
    const bool limited=color.range==VideoYuvRange::limited;
    const int yd=limited?219:255,cd=limited?224:255;
    const std::int64_t l=static_cast<std::int64_t>(yy-(limited?16:0))*255*16384*cd;
    const std::int64_t scale=255ll*yd;
    const std::int64_t divisor=static_cast<std::int64_t>(yd)*cd*16384;
    const auto channel=[&](std::int64_t chroma){
        return static_cast<unsigned>(std::clamp((l+scale*chroma+divisor/2)/divisor,static_cast<std::int64_t>(0),static_cast<std::int64_t>(255)));
    };
    return {channel(static_cast<std::int64_t>(kr)*vv),
            channel(-static_cast<std::int64_t>(kg_u)*uu-static_cast<std::int64_t>(kg_v)*vv),
            channel(static_cast<std::int64_t>(kb)*uu)};
}
// NV12: positive pitch, Y plane followed by interleaved UV, same pitch.
// Do not infer a chroma plane offset from unrelated allocation padding.
template<unsigned side=8>
inline std::array<std::byte,side*side*3> video_nv12_grid(std::span<const std::byte> bytes,
    std::size_t pitch,const VideoGeometry& geometry,VideoYuvColor color){
    const auto checked=video_geometry(geometry.width,geometry.height,geometry.visible);
    const auto w=checked.width,h=checked.height;
    const auto& r=checked.visible;
    constexpr std::size_t limit=64u*1024u*1024u;
    if((w&1u)||(h&1u)||pitch<w||pitch>limit||bytes.size()>limit||
       pitch>limit/(static_cast<std::size_t>(h)+h/2u))
        throw std::runtime_error("Invalid NV12 geometry or pitch");
    const auto ysize=pitch*h,required=ysize+pitch*(h/2u);
    if(bytes.size()!=required)throw std::runtime_error("Ambiguous or truncated NV12 surface extent");
    static_assert(side==8||side==32||side==96);
    std::array<std::byte,side*side*3> result{};
    for(unsigned gy=0;gy<side;++gy)for(unsigned gx=0;gx<side;++gx){
        const auto x0=r.x+gx*r.width/side,x1=r.x+std::max(gx*r.width/side+1,(gx+1)*r.width/side);
        const auto y0=r.y+gy*r.height/side,y1=r.y+std::max(gy*r.height/side+1,(gy+1)*r.height/side);
        std::array<std::uint64_t,3> sums{};
        for(unsigned y=y0;y<y1;++y)for(unsigned x=x0;x<x1;++x){
            const auto uv=ysize+(y/2u)*pitch+(x&~1u);
            const auto rgb=video_yuv_rgb(std::to_integer<unsigned>(bytes[y*pitch+x]),
                std::to_integer<unsigned>(bytes[uv]),std::to_integer<unsigned>(bytes[uv+1]),color);
            for(unsigned c=0;c<3;++c)sums[c]+=rgb[c];
        }
        const auto n=static_cast<std::uint64_t>(x1-x0)*(y1-y0);
        for(unsigned c=0;c<3;++c)result[(gy*side+gx)*3+c]=static_cast<std::byte>((sums[c]+n/2)/n);
    }
    return result;
}
}
