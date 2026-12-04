#pragma once
#include "image_processing/image_sequence_ipc.hpp"
#include "image_processing/native_tiff_ipc.hpp"
#include "professional_media/dng_blocks.hpp"
#include "professional_media/float_raster.hpp"
#include "professional_media/psd_composite.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "professional_media/compressed_tiff.hpp"
#endif
#include "image_processing/gif_sequence.hpp"
#include "image_processing/webp_sequence.hpp"
#include "image_sequence_wic.hpp"
#include "sequence_color.hpp"
#include "wic_streaming_decode.hpp"
#include "large_still_decode.hpp"
#include <webp/decode.h>
#ifdef MEDIA_SEQUENCE_EXTENDED_SDK
#include "image_sequence_jxl.hpp"
#include "image_sequence_heif.hpp"
#endif

namespace media_worker {
template<class Publish>
std::size_t decode_sequence_request(std::span<const std::byte> input,
    std::span<std::byte> output,Publish&& publish,bool managed=false) {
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
    std::vector<std::byte> profile;
    const auto animation=[&](std::uint32_t w,std::uint32_t h) {
        return [&,w,h](std::uint32_t index,const Frame& f,std::span<const Pixel> p) {
            if(managed&&!profile.empty()){
                const auto converted=sequence_color::icc(p,profile);
                publish(write_page(page_output,index,Kind::animation,w,h,f,converted,limits,FrameColor::icc_srgb));
            }else publish(write_page(page_output,index,Kind::animation,w,h,f,p,limits,managed?FrameColor::assumed_srgb:FrameColor::native));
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
        if(managed)profile=sequence_detail::png_profile(input,limits);
        const auto info=decode_apng_wic(input,animation(apng_detail::be(input,16),
            apng_detail::be(input,20)),limits);
        summary={Kind::animation,Codec::apng,info.frames,info.width,info.height,
            Repeat::total_plays,info.plays,0,info.default_is_frame?1u:0u};
    } else if(match(0,"RIFF")&&match(8,"WEBP")) {
        WebPBitstreamFeatures features{};
        if(WebPGetFeatures(reinterpret_cast<const std::uint8_t*>(input.data()),input.size(),&features)
            !=VP8_STATUS_OK||!features.has_animation||features.width<=0||features.height<=0)
            throw std::runtime_error("Invalid animated WebP header");
        if(managed){
            const WebPData data{reinterpret_cast<const std::uint8_t*>(input.data()),input.size()};
            std::unique_ptr<WebPDemuxer,decltype(&WebPDemuxDelete)> demux(WebPDemux(&data),&WebPDemuxDelete);
            if(!demux)throw std::runtime_error("WebP color metadata");
            WebPChunkIterator it{};
            if(WebPDemuxGetChunk(demux.get(),"ICCP",1,&it)){
                if(it.num_chunks!=1||it.chunk.size<132||it.chunk.size>4u*1024u*1024u){
                    WebPDemuxReleaseChunkIterator(&it);throw std::runtime_error("WebP ICC extent");
                }
                const auto bytes=std::span(reinterpret_cast<const std::byte*>(it.chunk.bytes),it.chunk.size);
                profile.assign(bytes.begin(),bytes.end());WebPDemuxReleaseChunkIterator(&it);
            }
        }
        const auto info=decode_webp_animation(input,animation(static_cast<std::uint32_t>(features.width),
            static_cast<std::uint32_t>(features.height)),limits);
        if(info.width!=static_cast<std::uint32_t>(features.width)||
            info.height!=static_cast<std::uint32_t>(features.height))
            throw std::runtime_error("WebP canvas metadata mismatch");
        summary={Kind::animation,Codec::webp,info.frames,info.width,info.height,
            Repeat::webp_loop,info.loop_count,info.background_argb,0};
    } else if(match(0,"II")||match(0,"MM")) {
        const auto count=decode_tiff_pages_wic(input,[&](auto i,auto w,auto h,auto p,FrameColor color) {
            const Frame f{{0,0,w,h},{0,0},Blend::source,Disposal::keep,{}};
            publish(write_page(page_output,i,Kind::pages,w,h,f,p,limits,color));
        },limits,managed);
        summary={Kind::pages,Codec::tiff,count,0,0,Repeat::unspecified,0,0,0};
#ifdef MEDIA_SEQUENCE_EXTENDED_SDK
    } else if(match(0,std::string_view("\xff\x0a",2))||
        match(0,std::string_view("\x00\x00\x00\x0cJXL \x0d\x0a\x87\x0a",12))) {
        summary=decode_jxl_sequence(input,[&](auto i,auto w,auto h,const Frame& f,auto p,FrameColor color){
            publish(write_page(page_output,i,Kind::animation,w,h,f,p,limits,color));
        },limits,managed);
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
        summary=decode_heif_sequence(input,[&](auto i,auto w,auto h,const Frame& f,auto p,FrameColor color){
            publish(write_page(page_output,i,Kind::animation,w,h,f,p,limits,color));
        },limits,managed);
#endif
    } else {
        throw std::runtime_error("Sequence codec not implemented");
    }
    return write_summary(output,summary,limits);
}
template<class Publish>
std::size_t decode_native_tiff_request(std::span<const std::byte> request,
    std::span<std::byte> output,Publish&& publish){
    namespace tiff=media::native_tiff;
    if(request.size()!=tiff::request_bytes||media::wire_read(request,0)!=tiff::version||
        output.size()<tiff::block_header+tiff::max_chunk_bytes||media::wire_read(request,20)>21)
        throw std::runtime_error("Invalid typed TIFF worker request");
    const auto u64=[&](std::size_t at){
        return media::wire_read(request,at)|(static_cast<std::uint64_t>(media::wire_read(request,at+4))<<32);
    };
    const auto handle_value=u64(4),length=u64(12);
    if(!handle_value||handle_value>std::numeric_limits<std::uintptr_t>::max()||
        length<8||length>tiff::Limits{}.source_bytes)
        throw std::runtime_error("Invalid inherited TIFF source");
    const auto handle=reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle_value));
    LARGE_INTEGER size{};
    if(GetFileType(handle)!=FILE_TYPE_DISK||!GetFileSizeEx(handle,&size)||size.QuadPart<0||
        static_cast<std::uint64_t>(size.QuadPart)!=length)
        throw std::runtime_error("Inherited TIFF handle size mismatch");
    const auto read=[&](std::uint64_t at,std::span<std::byte> bytes){
        if(at>length||bytes.size()>length-at||bytes.size()>std::numeric_limits<DWORD>::max())
            throw std::runtime_error("TIFF read outside source");
        LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(at);
        DWORD actual{};
        if(!SetFilePointerEx(handle,position,nullptr,FILE_BEGIN)||
            !ReadFile(handle,bytes.data(),static_cast<DWORD>(bytes.size()),&actual,nullptr)||
            actual!=bytes.size())
            throw std::runtime_error("Incomplete TIFF handle read");
    };
    std::uint32_t chunks=0;
    const auto sink=[&](const auto& page,const auto& region,auto bytes){
        if(chunks>=tiff::max_chunks)throw std::runtime_error("Typed TIFF output chunk budget");
        publish(tiff::write_block(output,page,region,bytes));
        ++chunks;
    };
    std::uint32_t pages{};
    const auto codec=media::wire_read(request,20);
    if(codec==23)pages=wic_streaming::decode(handle,length,read,sink,false,false,false,false,false,true);
    else if(codec==17||codec==18)pages=wic_streaming::decode(handle,length,read,sink,true,false,false,true,codec==18);
    else if(codec==16)pages=wic_streaming::decode(handle,length,read,sink,false,false,true);
    else if(codec==13)pages=wic_streaming::decode(handle,length,read,sink,false,true);
    else if(codec==11)pages=wic_streaming::decode(handle,length,read,sink,true);
    else if(codec>=7)pages=large_still::decode(handle,length,codec,sink);
    else if(codec==6)pages=media::psd::decode(length,read,sink);
    else if(codec==5)pages=wic_streaming::decode(handle,length,read,sink);
    else if(codec==4)pages=media::float_raster::rgbe(length,read,sink);
    else if(codec==3)pages=media::float_raster::pfm(length,read,sink);
    else if(codec==2)pages=media::dng::decode(length,read,sink);
    else if(codec==1){
#ifdef MEDIA_PROFESSIONAL_CODECS
        pages=tiff::decode_compressed(length,read,sink);
#else
        throw std::runtime_error("Professional compressed TIFF backend not built");
#endif
    }else pages=tiff::decode(length,read,sink);
    media::wire_write(output,0,tiff::version);media::wire_write(output,4,2);
    media::wire_write(output,8,pages);media::wire_write(output,12,chunks);
    return tiff::footer_bytes;
}
} // namespace media_worker
