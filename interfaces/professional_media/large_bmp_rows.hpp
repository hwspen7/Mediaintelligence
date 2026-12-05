#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace media::large_bmp {
// Strict 24-bit BI_RGB. Caller owns the encoded view and consumes each band
// synchronously. No band exceeds the supplied transport budget.
template<class Geometry,class Sink>
void decode(std::span<const std::byte> in, std::size_t chunk_bytes, Geometry&& valid, Sink&& sink){
    const auto le=[&](unsigned at,unsigned n){
        if(at>in.size()||n>in.size()-at)throw std::runtime_error("Truncated BMP field");
        std::uint32_t value=0;
        for(unsigned i=0;i<n;++i)value|=std::to_integer<std::uint32_t>(in[at+i])<<(8*i);
        return value;
    };
    // A packed DIB contains the same BITMAPINFOHEADER and raster without
    // the 14-byte BMP file header. Keep both paths subject to identical checks.
    const bool bmp=in.size()>=2&&le(0,2)==0x4d42;
    const unsigned header=bmp?14u:0u;
    const unsigned pixels_at=header+40u;
    if(in.size()<pixels_at||
        (bmp&&(le(2,4)!=in.size()||le(6,4)||le(10,4)!=pixels_at))||
        le(header,4)!=40||le(header+12,2)!=1||le(header+14,2)!=24||
        le(header+16,4)||le(header+32,4))
        throw std::runtime_error("Unsupported BMP/DIB layout");
    const auto w=le(header+4,4),raw_h=le(header+8,4);
    const bool top=(raw_h&0x80000000u)!=0;
    const auto h=top?0u-raw_h:raw_h;
    if(!valid(w,h))throw std::runtime_error("BMP geometry");
    const auto row=static_cast<std::size_t>(w)*3;
    const auto stride=(row+3)&~std::size_t{3};
    if(static_cast<std::uint64_t>(stride)*h!=in.size()-pixels_at||(le(header+20,4)&&le(header+20,4)!=static_cast<std::uint64_t>(stride)*h))
        throw std::runtime_error("BMP extent");
    if(!row||chunk_bytes<row||chunk_bytes>4u*1024u*1024u)throw std::runtime_error("BMP chunk budget");
    const auto rows=static_cast<unsigned>(std::min<std::size_t>(h,chunk_bytes/row));
    std::vector<std::byte> pixels(static_cast<std::size_t>(rows)*row);
    for(unsigned y=0;y<h;){
        const auto take=std::min(rows,h-y);
        for(unsigned j=0;j<take;++j){
            const auto src=pixels_at+static_cast<std::size_t>(top?y+j:h-1-y-j)*stride;
            const auto dst=static_cast<std::size_t>(j)*row;
            for(std::size_t x=0;x<row;x+=3){
                pixels[dst+x]=in[src+x+2];pixels[dst+x+1]=in[src+x+1];pixels[dst+x+2]=in[src+x];
            }
        }
        sink(w,h,y,take,std::span<const std::byte>(pixels).first(take*row));
        y+=take;
    }
}
}
