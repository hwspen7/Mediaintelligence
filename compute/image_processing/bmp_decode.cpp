#include "image_processing/bmp_decode.hpp"
#include <stdexcept>
namespace media {
namespace {
unsigned byte(std::span<const std::byte> b,std::size_t i){return std::to_integer<unsigned>(b[i]);}
std::uint32_t le(std::span<const std::byte> b,std::size_t i,unsigned n){
    std::uint32_t result{};
    for(unsigned j=0;j<n;++j)result|=byte(b,i+j)<<(8*j);
    return result;
}
}
DecodedDimensions decode_bmp_rgb(std::span<const std::byte> input,std::span<std::byte> output){
    if(input.size()<54||input.size()>bmp_ipc_limit||byte(input,0)!=66||byte(input,1)!=77||
       le(input,2,4)!=input.size()||le(input,6,4)!=0||le(input,10,4)!=54||
       le(input,14,4)!=40||le(input,26,2)!=1||le(input,28,2)!=24||
       le(input,30,4)!=0||le(input,46,4)!=0)
        throw std::invalid_argument("Unsupported or malformed BMP");
    const auto w=le(input,18,4),raw_h=le(input,22,4);
    const bool top=(raw_h&0x80000000u)!=0;
    const auto h=top?0u-raw_h:raw_h;
    if(!w||!h||w>8192||h>8192)throw std::invalid_argument("BMP dimensions exceed policy");
    const auto row=static_cast<std::size_t>(w)*3;
    const auto stride=(row+3)&~std::size_t{3};
    const auto pixels=row*h,encoded=stride*h;
    if(pixels>bmp_ipc_limit||pixels>output.size()||encoded!=input.size()-54||
       (le(input,34,4)!=0&&le(input,34,4)!=encoded))
        throw std::invalid_argument("BMP pixel extent exceeds policy or file bounds");
    for(std::size_t y=0;y<h;++y){
        const auto src=54+(top?y:h-1-y)*stride;
        const auto dst=y*row;
        for(std::size_t x=0;x<row;x+=3){
            output[dst+x]=input[src+x+2];
            output[dst+x+1]=input[src+x+1];
            output[dst+x+2]=input[src+x];
        }
    }
    return {w,h,pixels};
}
}
