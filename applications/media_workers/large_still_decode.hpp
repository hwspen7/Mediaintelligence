#pragma once
#include "image_processing/bmp_decode.hpp"
#include "image_processing/native_tiff.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include <windows.h>
#include <webp/decode.h>
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "professional_still_decode.hpp"
#include "raw_native_decode.hpp"
#endif

namespace media_worker::large_still {
struct ReadOnlyView {
    HANDLE mapping{};const void* data{};
    ReadOnlyView(HANDLE handle,std::uint64_t length){
        if(length<8||length>media::still_source_limit)throw std::runtime_error("Encoded still source budget");
        mapping=CreateFileMappingW(handle,nullptr,PAGE_READONLY,0,0,nullptr);
        if(!mapping)throw std::runtime_error("Create read-only still mapping");
        data=MapViewOfFile(mapping,FILE_MAP_READ,0,0,static_cast<SIZE_T>(length));
        if(!data){CloseHandle(mapping);mapping=nullptr;throw std::runtime_error("Map read-only still source");}
    }
    ReadOnlyView(const ReadOnlyView&)=delete;
    ReadOnlyView& operator=(const ReadOnlyView&)=delete;
    ~ReadOnlyView(){if(data)UnmapViewOfFile(data);if(mapping)CloseHandle(mapping);}
};
template<class Sink>
void emit_rgb(unsigned w,unsigned h,std::span<const std::byte> rgb,Sink&& sink){
    namespace typed=media::native_tiff;
    if(!media::valid_analysis_geometry(w,h)||rgb.size()!=static_cast<std::uint64_t>(w)*h*3)
        throw std::runtime_error("Still output geometry");
    const auto stride=static_cast<std::size_t>(w)*3;
    const auto rows=static_cast<unsigned>(typed::Limits{}.chunk_bytes/stride);
    const typed::Page page{0,w,h,3,8,1,2,1,true,{},0};
    for(unsigned y=0;y<h;){
        const auto take=std::min(rows,h-y);
        sink(page,typed::Region{0,y,w,take},rgb.subspan(static_cast<std::size_t>(y)*stride,take*stride));
        y+=take;
    }
}
template<class Sink>
std::uint32_t decode(HANDLE handle,std::uint64_t length,unsigned codec,Sink&& sink){
    namespace typed=media::native_tiff;
    ReadOnlyView map(handle,length);
    const std::span<const std::byte> in(static_cast<const std::byte*>(map.data),static_cast<std::size_t>(length));
    if(codec==9){
        // Preserve the strict BI_RGB 24-bit subset. Only the transfer and
        // raster extent have changed; no external BMP metadata is interpreted.
        const auto le=[&](unsigned at,unsigned n){return typed::integer(in,at,n,true);};
        if(in.size()<54||le(0,2)!=0x4d42||le(2,4)!=length||le(6,4)||le(10,4)!=54||
            le(14,4)!=40||le(26,2)!=1||le(28,2)!=24||le(30,4)||le(46,4))
            throw std::runtime_error("Unsupported BMP layout");
        const auto w=static_cast<unsigned>(le(18,4)),raw_h=static_cast<unsigned>(le(22,4));
        const bool top=(raw_h&0x80000000u)!=0;
        const auto h=top?0u-raw_h:raw_h;
        if(!media::valid_analysis_geometry(w,h))throw std::runtime_error("BMP geometry");
        const auto stride=(static_cast<std::size_t>(w)*3+3)&~std::size_t{3};
        if(stride*h!=length-54||(le(34,4)&&le(34,4)!=stride*h))throw std::runtime_error("BMP extent");
        const auto row=static_cast<std::size_t>(w)*3;
        const auto rows=static_cast<unsigned>(typed::Limits{}.chunk_bytes/row);
        std::vector<std::byte> pixels(static_cast<std::size_t>(rows)*row);
        const typed::Page page{0,w,h,3,8,1,2,1,true,{},0};
        for(unsigned y=0;y<h;){
            const auto take=std::min(rows,h-y);
            for(unsigned j=0;j<take;++j){
                const auto src=54+(top?y+j:h-1-y-j)*stride;
                const auto dst=static_cast<std::size_t>(j)*row;
                for(std::size_t x=0;x<row;x+=3){
                    pixels[dst+x]=in[src+x+2];pixels[dst+x+1]=in[src+x+1];pixels[dst+x+2]=in[src+x];
                }
            }
            sink(page,typed::Region{0,y,w,take},std::span<const std::byte>(pixels).first(take*row));
            y+=take;
        }
        return 1;
    }
    std::vector<std::byte> rgb;
    const auto prepare=[&](unsigned w,unsigned h){
        if(!media::valid_analysis_geometry(w,h))throw std::runtime_error("Still raster budget");
        rgb.resize(static_cast<std::size_t>(w)*h*3);
        return std::span<std::byte>(rgb);
    };
    media::DecodedDimensions result{};
    if(codec==10){
        const auto* input=reinterpret_cast<const std::uint8_t*>(in.data());
        WebPBitstreamFeatures features{};
        if(WebPGetFeatures(input,in.size(),&features)!=VP8_STATUS_OK||features.has_animation||
            features.width<=0||features.height<=0)throw std::runtime_error("Invalid static WebP");
        const auto w=static_cast<unsigned>(features.width),h=static_cast<unsigned>(features.height);
        const auto out=prepare(w,h);
        if(!WebPDecodeRGBInto(input,in.size(),reinterpret_cast<std::uint8_t*>(out.data()),out.size(),features.width*3))
            throw std::runtime_error("WebP decode failed");
        result={w,h,out.size()};
    }else{
#ifdef MEDIA_PROFESSIONAL_CODECS
        if(codec==12)result=decode_raw_rgb_impl(in,prepare);
        else if(codec!=7&&codec!=8)throw std::runtime_error("Unknown professional still mode");
        else if(professional_still::is_heif(in))result=professional_still::heif_impl(in,prepare,codec==8);
        else if(professional_still::is_jxl(in))result=professional_still::jxl_impl(in,prepare,codec==8);
        else throw std::runtime_error("Not a professional still image");
#else
        throw std::runtime_error("Professional still SDK not built");
#endif
    }
    if(result.bytes!=rgb.size())throw std::runtime_error("Incomplete professional raster");
    emit_rgb(result.width,result.height,rgb,sink);
    return 1;
}
}
