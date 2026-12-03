#pragma once
#include "image_processing/bmp_decode.hpp"
#include "image_processing/native_tiff.hpp"
#include "professional_media/large_bmp_rows.hpp"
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
        media::large_bmp::decode(in,typed::Limits{}.chunk_bytes,media::valid_analysis_geometry,
            [&](unsigned w,unsigned h,unsigned y,unsigned rows,std::span<const std::byte> pixels){
                const typed::Page page{0,w,h,3,8,1,2,1,true,{},0};
                sink(page,typed::Region{0,y,w,rows},pixels);
            });
        return 1;
    }
    std::vector<std::byte> rgb;
    const auto prepare=[&](unsigned w,unsigned h){
        if(!media::valid_analysis_geometry(w,h))throw std::runtime_error("Still raster budget");
        rgb.resize(static_cast<std::size_t>(w)*h*3);
        return std::span<std::byte>(rgb);
    };
    media::DecodedDimensions result{};
#ifdef MEDIA_PROFESSIONAL_CODECS
    if(codec==14||codec==19){
        // The SDK produces normalized RGB(A)16, not original compressed YUV
        // or codestream coefficients. Keep alpha and label that domain.
        const auto band=[&](unsigned w,unsigned h,unsigned y,std::span<const media::sequence::Pixel> p){
            const typed::Page page{0,w,h,4,16,1,2,1,true,{2},1};
            if(p.empty()||p.size()%w||p.size()>typed::Limits{}.chunk_bytes/8)
                throw std::runtime_error("Invalid professional native band");
            sink(page,typed::Region{0,y,w,static_cast<unsigned>(p.size()/w)},std::as_bytes(p));
        };
        const auto managed=[&](unsigned w,unsigned h,unsigned y,std::span<const double> p,unsigned domain){
            const typed::Page page{0,w,h,3,64,3,2,1,true,{},0,static_cast<typed::ColorDomain>(domain)};
            const auto stride=static_cast<std::size_t>(w)*3;
            const auto rows=static_cast<unsigned>(typed::Limits{}.chunk_bytes/(stride*sizeof(double)));
            if(!rows||p.empty()||p.size()%stride)throw std::runtime_error("Invalid managed still band");
            const auto height=static_cast<unsigned>(p.size()/stride);
            for(unsigned row=0;row<height;){
                const auto n=std::min(rows,height-row);
                sink(page,typed::Region{0,y+row,w,n},std::as_bytes(p.subspan(static_cast<std::size_t>(row)*stride,n*stride)));
                row+=n;
            }
        };
        if(professional_still::is_heif(in)){
            if(codec==19)static_cast<void>(professional_still::heif_impl(in,prepare,true,{},managed));
            else static_cast<void>(professional_still::heif_impl(in,prepare,false,band));
        }
        else if(professional_still::is_jxl(in)){
            const auto float_band=[&](unsigned w,unsigned h,unsigned y,std::span<const float> p){
                const typed::Page page{0,w,h,4,32,3,2,1,true,{2},1};
                if(p.empty()||p.size()%(static_cast<std::size_t>(w)*4)||p.size_bytes()>typed::Limits{}.chunk_bytes)
                    throw std::runtime_error("Invalid JPEG XL float band");
                sink(page,typed::Region{0,y,w,static_cast<unsigned>(p.size()/(static_cast<std::size_t>(w)*4))},std::as_bytes(p));
            };
            if(codec==19)static_cast<void>(professional_still::jxl_impl(in,prepare,true,{},float_band,managed));
            else static_cast<void>(professional_still::jxl_impl(in,prepare,false,band,float_band));
        }
        else throw std::runtime_error("Not a professional still image");
        return 1;
    }
    if(codec==15){
        const auto native=[&](unsigned w,unsigned h,std::span<const std::byte> bytes){
            const typed::Page page{0,w,h,3,16,1,2,1,true,{},0};
            const auto stride=static_cast<std::size_t>(w)*6;
            const auto rows=static_cast<unsigned>(typed::Limits{}.chunk_bytes/stride);
            if(!rows||bytes.size()!=stride*h)throw std::runtime_error("RAW RGB16 band extent");
            for(unsigned y=0;y<h;){
                const auto n=std::min(rows,h-y);
                sink(page,typed::Region{0,y,w,n},bytes.subspan(static_cast<std::size_t>(y)*stride,n*stride));
                y+=n;
            }
        };
        static_cast<void>(decode_raw_rgb_impl(in,prepare,native));return 1;
    }
#endif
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
