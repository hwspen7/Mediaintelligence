#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <cstddef>
#include <stdexcept>
namespace media {
inline constexpr std::size_t frame_header_bytes=16;
inline constexpr std::uint32_t frame_magic=0x3146494du;
inline constexpr std::uint32_t rgb_frame_kind=1,bmp_request_kind=2,video_request_kind=3,video_response_kind=4,worker_error_kind=5,color_managed_request_kind=10,raw_image_request_kind=11;
inline constexpr std::size_t request_nonce_bytes=16;
inline constexpr std::uint32_t frame_max_payload=32u*1024u*1024u+24u;
inline std::uint32_t wire_read(std::span<const std::byte> bytes,std::size_t offset){
    if(offset>bytes.size()||bytes.size()-offset<4)throw std::invalid_argument("Truncated frame field");
    std::uint32_t value{};
    for(unsigned i=0;i<4;++i)value|=std::to_integer<std::uint32_t>(bytes[offset+i])<<(8*i);
    return value;
}
inline void wire_write(std::span<std::byte> bytes,std::size_t offset,std::uint32_t value){
    if(offset>bytes.size()||bytes.size()-offset<4)throw std::invalid_argument("Truncated frame field");
    for(unsigned i=0;i<4;++i)bytes[offset+i]=static_cast<std::byte>((value>>(8*i))&255u);
}
inline constexpr auto crc32c_table=[]{
    std::array<std::uint32_t,256> table{};
    for(std::uint32_t i=0;i<256;++i){
        auto n=i;
        for(unsigned bit=0;bit<8;++bit)n=(n>>1)^((n&1u)?0x82f63b78u:0u);
        table[i]=n;
    }
    return table;
}();
inline std::uint32_t frame_crc(std::span<const std::byte> bytes){
    std::uint32_t crc=0xffffffffu;
    for(auto value:bytes)crc=crc32c_table[(crc^std::to_integer<unsigned>(value))&255u]^(crc>>8);
    return crc^0xffffffffu;
}
// Fixed little-endian framing. CRC detects accidental corruption, not forgery.
inline void seal_frame(std::span<std::byte> buffer,std::uint32_t kind,std::size_t payload){
    if(!kind||payload>frame_max_payload||buffer.size()<frame_header_bytes||
       payload>buffer.size()-frame_header_bytes)throw std::invalid_argument("Invalid frame extent");
    wire_write(buffer,4,kind);
    wire_write(buffer,8,static_cast<std::uint32_t>(payload));
    wire_write(buffer,12,frame_crc(buffer.subspan(frame_header_bytes,payload)));
    wire_write(buffer,0,frame_magic);
}
inline std::span<const std::byte> open_frame(std::span<const std::byte> buffer,std::uint32_t kind){
    if(!kind||wire_read(buffer,0)!=frame_magic||wire_read(buffer,4)!=kind)
        throw std::invalid_argument("Unknown frame schema or kind");
    const auto length=wire_read(buffer,8),checksum=wire_read(buffer,12);
    if(length>frame_max_payload||length>buffer.size()-frame_header_bytes)
        throw std::invalid_argument("Frame extent exceeds mapping");
    const auto payload=buffer.subspan(frame_header_bytes,length);
    if(frame_crc(payload)!=checksum)throw std::invalid_argument("Frame checksum mismatch");
    return payload;
}
}
