#pragma once
#include "image_processing/bmp_decode.hpp"
#include <libraw/libraw.h>
#include <memory>
#include <cstring>
#include <string>

namespace media_worker {
// Full sensor decompression followed by LibRaw's color processing. The
// decoded image is a review RGB8 projection, not original mosaic evidence.
inline media::DecodedDimensions decode_raw_rgb(std::span<const std::byte> input,std::span<std::byte> output){
    if(input.empty()||input.size()>media::bmp_ipc_limit)
        throw std::runtime_error("RAW encoded input exceeds policy");
    LibRaw decoder;
    auto& data=decoder.imgdata;
    data.rawparams.max_raw_memory_mb=128;
    data.rawparams.use_rawspeed=0;
    data.rawparams.use_dngsdk=0;
    const auto check=[](int error){
        if(error!=LIBRAW_SUCCESS)
            throw std::runtime_error("RAW decode failed: "+std::to_string(error));
    };
    check(decoder.open_buffer(input.data(),input.size()));
    const auto& geometry=data.sizes;
    const auto sensor=static_cast<std::uint64_t>(geometry.raw_width)*geometry.raw_height;
    if(!sensor||sensor>16ull*1024*1024||!geometry.width||!geometry.height||
        geometry.width>8192||geometry.height>8192)
        throw std::runtime_error("RAW sensor extent exceeds policy");
    data.params.output_bps=16;
    data.params.output_color=1;
    data.params.use_camera_wb=1;
    data.params.use_auto_wb=0;
    data.params.no_auto_bright=1;
    data.params.gamm[0]=1./2.4;
    data.params.gamm[1]=12.92;
    check(decoder.unpack());
    check(decoder.dcraw_process());
    int error=0;
    std::unique_ptr<libraw_processed_image_t,decltype(&LibRaw::dcraw_clear_mem)> image(
        decoder.dcraw_make_mem_image(&error),&LibRaw::dcraw_clear_mem);
    check(error);
    if(!image||image->type!=LIBRAW_IMAGE_BITMAP||image->colors!=3||image->bits!=16||
        !image->width||!image->height||image->width>8192||image->height>8192)
        throw std::runtime_error("Unsupported RAW processed sample representation");
    const auto samples=static_cast<std::uint64_t>(image->width)*image->height*3;
    if(samples>output.size()||samples*2!=image->data_size)
        throw std::runtime_error("RAW processed extent exceeds response");
    for(std::size_t i=0;i<static_cast<std::size_t>(samples);++i){
        std::uint16_t sample{};
        std::memcpy(&sample,image->data+i*2,2);
        output[i]=static_cast<std::byte>((static_cast<unsigned>(sample)+128u)/257u);
    }
    return {image->width,image->height,static_cast<std::size_t>(samples)};
}
}
