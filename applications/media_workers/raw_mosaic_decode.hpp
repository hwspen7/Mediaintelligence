#pragma once
#include "professional_media/raw_mosaic.hpp"
#include <libraw/libraw.h>
#include <windows.h>
#include <limits>
#include <cstring>

namespace media_worker::raw_mosaic {
namespace protocol=media::native_raw;
template<class Publish>
std::size_t decode(std::span<const std::byte> request,std::span<std::byte> output,Publish&& publish){
    static_assert(std::endian::native==std::endian::little);
    if(request.size()!=protocol::request_bytes||media::wire_read(request,0)!=protocol::version)
        throw std::runtime_error("Invalid native RAW request");
    const auto u64=[&](std::size_t at){return media::wire_read(request,at)|
        (static_cast<std::uint64_t>(media::wire_read(request,at+4))<<32);};
    const auto handle_value=u64(4),length=u64(12);
    if(!handle_value||handle_value>std::numeric_limits<std::uintptr_t>::max()||
        length<16||length>protocol::source_limit)
        throw std::runtime_error("RAW source extent invalid");
    const auto handle=reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle_value));
    LARGE_INTEGER actual{};
    if(GetFileType(handle)!=FILE_TYPE_DISK||!GetFileSizeEx(handle,&actual)||actual.QuadPart<0||
        static_cast<std::uint64_t>(actual.QuadPart)!=length)
        throw std::runtime_error("RAW source handle mismatch");
    struct Mapping{HANDLE value;~Mapping(){if(value)CloseHandle(value);}} mapping{
        CreateFileMappingW(handle,nullptr,PAGE_READONLY,0,0,nullptr)};
    if(!mapping.value)throw std::runtime_error("Cannot map read-only RAW source");
    struct View{const void* value;~View(){if(value)UnmapViewOfFile(value);}} view{
        MapViewOfFile(mapping.value,FILE_MAP_READ,0,0,static_cast<SIZE_T>(length))};
    if(!view.value)throw std::runtime_error("Cannot view RAW source");
    LibRaw decoder;
    auto& data=decoder.imgdata;
    data.rawparams.max_raw_memory_mb=128;
    data.rawparams.use_rawspeed=0;data.rawparams.use_dngsdk=0;
    const auto check=[](int e){if(e!=LIBRAW_SUCCESS)throw std::runtime_error("RAW sensor decode failed: "+std::to_string(e));};
    check(decoder.open_buffer(view.value,static_cast<std::size_t>(length)));
    const auto sensor=static_cast<std::uint64_t>(data.sizes.raw_width)*data.sizes.raw_height;
    if(!sensor||sensor>protocol::sample_limit)throw std::runtime_error("RAW sensor sample budget");
    // The codec unpacks the sensor before transport. This is not a claim
    // of random access within vendor-specific compressed bitstreams.
    check(decoder.unpack());
    const auto& raw=data.rawdata;
    const auto& sz=raw.sizes;
    const auto& color=raw.color;
    const auto& ip=raw.iparams;
    const bool integer=raw.raw_image!=nullptr,floating=raw.float_image!=nullptr;
    if(integer==floating)throw std::runtime_error("Only single-plane original RAW mosaics supported");
    protocol::Metadata m;
    m.width=sz.raw_width;m.height=sz.raw_height;m.left=sz.left_margin;m.top=sz.top_margin;
    m.active_width=sz.width;m.active_height=sz.height;m.bits=integer?16u:32u;m.format=integer?1u:3u;
    if(ip.colors<=0||ip.colors>4||sz.flip<0||sz.flip>7)
        throw std::runtime_error("Invalid RAW camera geometry");
    m.filters=ip.filters;m.colors=static_cast<unsigned>(ip.colors);m.flip=static_cast<unsigned>(sz.flip);
    m.black=color.black;m.white=color.maximum;m.black_height=color.cblack[4];m.black_width=color.cblack[5];
    const auto count=static_cast<std::uint64_t>(m.black_width)*m.black_height;
    if(count>4096||count>std::size(color.cblack)-6)
        throw std::runtime_error("RAW black-level repeat pattern exceeds policy");
    m.black_pattern.assign(color.cblack+6,color.cblack+6+static_cast<std::size_t>(count));
    for(unsigned i=0;i<4;++i){
        m.channel_black[i]=color.cblack[i];m.camera_wb[i]=color.cam_mul[i];m.daylight_wb[i]=color.pre_mul[i];
    }
    if(m.filters==9)for(unsigned y=0;y<6;++y)for(unsigned x=0;x<6;++x)
        m.xtrans[y*6+x]=static_cast<std::uint8_t>(ip.xtrans_abs[y][x]);
    protocol::validate(m);
    const auto row_bytes=static_cast<std::size_t>(m.width)*(m.bits/8);
    const auto pitch=static_cast<std::size_t>(sz.raw_pitch);
    if(pitch<row_bytes||pitch>row_bytes+65536||
        static_cast<std::uint64_t>(pitch)*m.height>128ull*1024*1024)
        throw std::runtime_error("Invalid RAW sensor pitch");
    const auto* samples=integer?reinterpret_cast<const std::byte*>(raw.raw_image):
        reinterpret_cast<const std::byte*>(raw.float_image);
    publish(protocol::write_metadata(output,m));
    const auto max_rows=static_cast<std::uint32_t>(protocol::chunk_bytes/row_bytes);
    if(!max_rows)throw std::runtime_error("RAW row exceeds transport budget");
    std::vector<std::byte> block(static_cast<std::size_t>(std::min(max_rows,m.height))*row_bytes);
    std::uint32_t chunks=0;
    for(std::uint32_t y=0;y<m.height;){
        const auto rows=std::min(max_rows,m.height-y);
        for(std::uint32_t j=0;j<rows;++j)
            std::memcpy(block.data()+static_cast<std::size_t>(j)*row_bytes,
                samples+static_cast<std::size_t>(y+j)*pitch,row_bytes);
        publish(protocol::write_block(output,m,{y,rows,std::span<const std::byte>(block).first(rows*row_bytes)}));
        y+=rows;++chunks;
    }
    media::wire_write(output,0,protocol::version);media::wire_write(output,4,3);
    media::wire_write(output,8,m.height);media::wire_write(output,12,chunks);media::wire_write(output,16,m.width);
    return protocol::footer_bytes;
}
}
