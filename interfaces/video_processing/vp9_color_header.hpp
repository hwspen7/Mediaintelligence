#pragma once
#include "video_processing/video_yuv_surface.hpp"
#include <optional>
namespace media {
// VP9 profile 0, key-frame uncompressed header. This is a color-policy
// parser only; the native decoder still validates and decodes the frame.
// See VP9 Bitstream & Decoding Process Specification, color_config.
struct Vp9ColorHeader {
    std::optional<VideoYuvMatrix> matrix;
    VideoYuvRange range;
};
inline Vp9ColorHeader parse_vp9_color_header(std::span<const std::byte> packet){
    if(packet.size()<5)throw std::invalid_argument("Truncated VP9 key-frame color header");
    const auto b=[&](std::size_t i){return std::to_integer<unsigned>(packet[i]);};
    if((b(0)>>6)!=2)throw std::invalid_argument("Invalid VP9 frame marker");
    if(b(0)&0x30u)throw std::invalid_argument("Only 8-bit VP9 profile 0 color is supported");
    if(b(0)&0x0cu)throw std::invalid_argument("VP9 stream must start with a key frame");
    if(b(1)!=0x49||b(2)!=0x83||b(3)!=0x42)
        throw std::invalid_argument("Invalid VP9 key-frame sync code");
    std::optional<VideoYuvMatrix> matrix;
    switch(b(4)>>5){
        case 0:break; // unspecified: container metadata or default
        case 1:case 3:matrix=VideoYuvMatrix::bt601;break;
        case 2:matrix=VideoYuvMatrix::bt709;break;
        case 5:matrix=VideoYuvMatrix::bt2020;break;
        default:throw std::invalid_argument("Unsupported VP9 bitstream color space");
    }
    return {matrix,(b(4)&0x10u)?VideoYuvRange::full:VideoYuvRange::limited};
}
}
