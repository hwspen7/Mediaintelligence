#pragma once
#include "image_processing/image_sequence_ipc.hpp"
#include "image_processing/gif_sequence.hpp"
#include "image_processing/webp_sequence.hpp"
#include "image_sequence_wic.hpp"
#include <webp/decode.h>
#ifdef MEDIA_SEQUENCE_EXTENDED_SDK
#include "image_sequence_jxl.hpp"
#include "image_sequence_heif.hpp"
#endif

namespace media_worker {
template<class Publish>
std::size_t decode_sequence_request(std::span<const std::byte> input,
    std::span<std::byte> output,Publish&& publish) {
    using namespace media::sequence;
    if(input.empty()||input.size()>media::bmp_ipc_limit||
        output.size()<page_header+16)
        throw std::runtime_error("Sequence IPC buffer exceeds policy");
    // The existing exchange allocates eight spare response bytes for the
    // legacy RGB geometry. Pages must fit the actual advertised page limit.
    auto page_output=output.first(output.size()-8);
    Limits limits;
    limits.max_input_bytes=media::bmp_ipc_limit;
    limits.max_canvas_pixels=std::min<std::uint64_t>(limits.max_canvas_pixels,
        (page_output.size()-page_header)/8);
    const auto match=[&](std::size_t at,std::string_view s) {
        return at<=input.size()&&s.size()<=input.size()-at&&
            std::string_view(reinterpret_cast<const char*>(input.data()+at),s.size())==s;
    };
    Summary summary;
    const auto animation=[&](std::uint32_t w,std::uint32_t h) {
        return [&,w,h](std::uint32_t index,const Frame& f,std::span<const Pixel> p) {
            publish(write_page(page_output,index,Kind::animation,w,h,f,p,limits));
        };
    };
    if(match(0,"GIF87a")||match(0,"GIF89a")) {
        if(input.size()<10)throw std::runtime_error("Truncated GIF header");
        const auto word=[&](std::size_t at) {
            return std::to_integer<std::uint32_t>(input[at])|
                (std::to_integer<std::uint32_t>(input[at+1])<<8);
        };
        const auto info=decode_gif(input,animation(word(6),word(8)),limits);
        summary={Kind::animation,Codec::gif,info.frames,info.width,info.height,
            info.has_repeat?Repeat::gif_repeats:Repeat::unspecified,info.repeat,0,0};
    } else if(input.size()>=apng_detail::signature.size()&&
        std::equal(apng_detail::signature.begin(),apng_detail::signature.end(),input.begin())) {
        const auto info=decode_apng_wic(input,animation(apng_detail::be(input,16),
            apng_detail::be(input,20)),limits);
        summary={Kind::animation,Codec::apng,info.frames,info.width,info.height,
            Repeat::total_plays,info.plays,0,info.default_is_frame?1u:0u};
    } else if(match(0,"RIFF")&&match(8,"WEBP")) {
        WebPBitstreamFeatures features{};
        if(WebPGetFeatures(reinterpret_cast<const std::uint8_t*>(input.data()),input.size(),&features)
            !=VP8_STATUS_OK||!features.has_animation||features.width<=0||features.height<=0)
            throw std::runtime_error("Invalid animated WebP header");
        const auto info=decode_webp_animation(input,animation(static_cast<std::uint32_t>(features.width),
            static_cast<std::uint32_t>(features.height)),limits);
        if(info.width!=static_cast<std::uint32_t>(features.width)||
            info.height!=static_cast<std::uint32_t>(features.height))
            throw std::runtime_error("WebP canvas metadata mismatch");
        summary={Kind::animation,Codec::webp,info.frames,info.width,info.height,
            Repeat::webp_loop,info.loop_count,info.background_argb,0};
    } else if(match(0,"II")||match(0,"MM")) {
        const auto count=decode_tiff_pages_wic(input,[&](auto i,auto w,auto h,auto p) {
            const Frame f{{0,0,w,h},{0,0},Blend::source,Disposal::keep,{}};
            publish(write_page(page_output,i,Kind::pages,w,h,f,p,limits));
        },limits);
        summary={Kind::pages,Codec::tiff,count,0,0,Repeat::unspecified,0,0,0};
#ifdef MEDIA_SEQUENCE_EXTENDED_SDK
    } else if(match(0,std::string_view("\xff\x0a",2))||
        match(0,std::string_view("\x00\x00\x00\x0cJXL \x0d\x0a\x87\x0a",12))) {
        summary=decode_jxl_sequence(input,[&](auto i,auto w,auto h,const Frame& f,auto p){
            publish(write_page(page_output,i,Kind::animation,w,h,f,p,limits));
        },limits);
    } else if(match(4,"ftyp")) {
        const auto size=apng_detail::be(input,0);
        if(size<16||size>input.size()||size%4)
            throw std::runtime_error("Invalid HEIF file type box");
        bool heif_brand=false;
        for(std::size_t at=8;at<size;at+=4){
            if(at==12)continue;
            heif_brand=heif_brand||match(at,"heic")||match(at,"heix")||match(at,"hevc")||
                match(at,"hevx")||match(at,"mif1")||match(at,"msf1")||match(at,"avif")||
                match(at,"avis")||match(at,"miaf");
        }
        if(!heif_brand)throw std::runtime_error("Unsupported HEIF file brand");
        summary=decode_heif_sequence(input,[&](auto i,auto w,auto h,const Frame& f,auto p){
            publish(write_page(page_output,i,Kind::animation,w,h,f,p,limits));
        },limits);
#endif
    } else {
        throw std::runtime_error("Sequence codec not implemented");
    }
    return write_summary(output,summary,limits);
}
} // namespace media_worker
