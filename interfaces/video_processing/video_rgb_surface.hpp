#pragma once
#include "video_processing/video_geometry.hpp"
#include <array>
#include <algorithm>
#include <cstddef>
#include <span>
#include <limits>
namespace media {
// Normalized top-row offset and signed physical stride. All pointer
// arithmetic happens only after the entire surface extent is validated.
class VideoRgbSurface {
    std::span<const std::byte> bytes_;
    std::int64_t top_,stride_;
    unsigned width_,height_;
public:
    VideoRgbSurface(std::span<const std::byte> bytes,std::size_t top,
                    std::int64_t stride,unsigned width,unsigned height):
        bytes_(bytes),top_(0),stride_(stride),width_(width),height_(height){
        static_cast<void>(video_geometry(width,height));
        constexpr std::size_t limit=64u*1024u*1024u;
        if(bytes.empty()||bytes.size()>limit||top>=bytes.size()||
           stride<-static_cast<std::int64_t>(limit)||stride>static_cast<std::int64_t>(limit))
            throw std::runtime_error("Invalid RGB surface extent");
        top_=static_cast<std::int64_t>(top);
        const auto pitch=stride<0?-stride:stride;
        const auto row_bytes=static_cast<std::int64_t>(width)*4;
        const auto last=top_+stride_*static_cast<std::int64_t>(height-1);
        const auto low=top_<last?top_:last,high=top_>last?top_:last;
        if(pitch<row_bytes||low<0||high+row_bytes>static_cast<std::int64_t>(bytes.size()))
            throw std::runtime_error("RGB surface row outside buffer");
    }
    [[nodiscard]] std::span<const std::byte> row(unsigned y) const{
        if(y>=height_)throw std::out_of_range("RGB surface row");
        return bytes_.subspan(static_cast<std::size_t>(top_+stride_*y),
                              static_cast<std::size_t>(width_)*4);
    }
};
// Integer area-bin mean of top-down visible BGRX samples; padding is excluded.
template<unsigned side=8>
inline std::array<std::byte,side*side*3> video_rgb_grid(const VideoRgbSurface& surface,const VideoGeometry& geometry){
    const auto& r=geometry.visible;
    static_assert(side==8||side==32||side==96);
    std::array<std::byte,side*side*3> grid{};
    for(unsigned gy=0;gy<side;++gy)for(unsigned gx=0;gx<side;++gx){
        const auto x0=r.x+gx*r.width/side;
        const auto x1=r.x+std::max(gx*r.width/side+1,(gx+1)*r.width/side);
        const auto y0=r.y+gy*r.height/side;
        const auto y1=r.y+std::max(gy*r.height/side+1,(gy+1)*r.height/side);
        std::array<std::uint64_t,3> sums{};
        for(unsigned y=y0;y<y1;++y){
            const auto row=surface.row(y);
            for(unsigned x=x0;x<x1;++x){
                const auto p=static_cast<std::size_t>(x)*4;
                if(p+3>=row.size())throw std::runtime_error("RGB pixel outside row");
                sums[0]+=std::to_integer<unsigned>(row[p+2]);
                sums[1]+=std::to_integer<unsigned>(row[p+1]);
                sums[2]+=std::to_integer<unsigned>(row[p]);
            }
        }
        const auto n=static_cast<std::uint64_t>(x1-x0)*(y1-y0);
        for(unsigned c=0;c<3;++c)grid[(gy*side+gx)*3+c]=static_cast<std::byte>((sums[c]+n/2)/n);
    }
    return grid;
}
}
