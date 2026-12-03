#pragma once
#include "image_processing/bmp_decode.hpp"
#include <libraw/libraw.h>
#include <memory>
#include <cstring>
#include <string>
#include <functional>

namespace media_worker {
// Full sensor decompression followed by LibRaw's color processing. The
// decoded image is a review RGB8 projection, not original mosaic evidence.
template<class Prepare>
media::DecodedDimensions decode_raw_rgb_impl(std::span<const std::byte> input,Prepare&& prepare,
    const std::function<void(unsigned,unsigned,std::span<const std::byte>)>& native={}){
    if(input.empty()||input.size()>media::still_source_limit)
        throw std::runtime_error("RAW encoded input exceeds policy");
    LibRaw decoder;
    auto& data=decoder.imgdata;
    data.rawparams.max_raw_memory_mb=768;
    data.rawparams.use_rawspeed=0;
    data.rawparams.use_dngsdk=0;
    const auto check=[](int error){
        if(error!=LIBRAW_SUCCESS)
            throw std::runtime_error("RAW decode failed: "+std::to_string(error));
    };
    check(decoder.open_buffer(input.data(),input.size()));
    const auto& geometry=data.sizes;
    const auto sensor=static_cast<std::uint64_t>(geometry.raw_width)*geometry.raw_height;
    if(!sensor||sensor>media::rgb_analysis_pixels||!media::valid_analysis_geometry(geometry.width,geometry.height))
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
        !media::valid_analysis_geometry(image->width,image->height))
        throw std::runtime_error("Unsupported RAW processed sample representation");
    const auto samples=static_cast<std::uint64_t>(image->width)*image->height*3;
    if(samples*2!=image->data_size)throw std::runtime_error("RAW processed extent exceeds response");
    if(native){
        native(image->width,image->height,{reinterpret_cast<const std::byte*>(image->data),image->data_size});
        return {image->width,image->height,static_cast<std::size_t>(samples)};
    }
    auto output=prepare(image->width,image->height);
    if(samples!=output.size())throw std::runtime_error("RAW RGB response extent");
    for(std::size_t i=0;i<static_cast<std::size_t>(samples);++i){
        std::uint16_t sample{};
        std::memcpy(&sample,image->data+i*2,2);
        output[i]=static_cast<std::byte>((static_cast<unsigned>(sample)+128u)/257u);
    }
    return {image->width,image->height,static_cast<std::size_t>(samples)};
}
inline media::DecodedDimensions decode_raw_rgb(std::span<const std::byte> input,std::span<std::byte> output){
    if(input.size()>media::bmp_ipc_limit)throw std::runtime_error("Legacy RAW source limit");
    return decode_raw_rgb_impl(input,[&](unsigned w,unsigned h){
        const auto n=static_cast<std::size_t>(w)*h*3;
        if(n>output.size())throw std::runtime_error("Legacy RAW response extent");
        return output.first(n);
    });
}
}
