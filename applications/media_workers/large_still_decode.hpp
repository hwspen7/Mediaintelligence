#pragma once
#include "image_processing/bmp_decode.hpp"
#include "image_processing/native_tiff.hpp"
#include "professional_media/large_bmp_rows.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include <windows.h>
#include <webp/decode.h>
#include "color_managed_decode.hpp"
#include <optional>
#include <limits>
#include "image_processing/high_precision_color.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "professional_still_decode.hpp"
#include "raw_native_decode.hpp"
#include "extended_image.hpp"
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
    if(codec==22){
        // Display-only scaled WebP. Do not approximate embedded profiles,
        // transparency, orientation metadata or animation: those use the
        // existing native review or OS display paths.
        const auto* input=reinterpret_cast<const std::uint8_t*>(in.data());
        const auto tag=[&](std::size_t at,std::string_view value){
            return at<=in.size()&&value.size()<=in.size()-at&&
                std::string_view(reinterpret_cast<const char*>(in.data()+at),value.size())==value;
        };
        if(in.size()<12||!tag(0,"RIFF")||!tag(8,"WEBP")||typed::integer(in,4,4,true)+8!=in.size())
            throw std::runtime_error("Invalid scaled WebP extent");
        for(std::size_t at=12;at<in.size();){
            if(in.size()-at<8)throw std::runtime_error("Truncated scaled WebP chunk");
            const auto n=typed::integer(in,at+4,4,true);
            if(n+(n&1u)>in.size()-at-8)throw std::runtime_error("Invalid scaled WebP chunk");
            if(tag(at,"ICCP")||tag(at,"EXIF")||tag(at,"ANIM")||tag(at,"ANMF")||tag(at,"ALPH"))
                throw std::runtime_error("Scaled WebP requires opaque untagged still");
            at+=8+static_cast<std::size_t>(n+(n&1u));
        }
        WebPDecoderConfig config{};
        if(!WebPInitDecoderConfig(&config))throw std::runtime_error("WebP decoder configuration");
        struct BufferGuard{WebPDecBuffer* buffer;~BufferGuard(){WebPFreeDecBuffer(buffer);}} guard{&config.output};
        if(WebPGetFeatures(input,in.size(),&config.input)!=VP8_STATUS_OK||config.input.has_animation||
            config.input.has_alpha||config.input.width<=0||config.input.height<=0)
            throw std::runtime_error("Invalid scaled WebP features");
        const auto source_w=static_cast<unsigned>(config.input.width),source_h=static_cast<unsigned>(config.input.height);
        if(!media::valid_analysis_geometry(source_w,source_h))throw std::runtime_error("Scaled WebP source geometry");
        const auto largest=std::max(source_w,source_h);
        const auto w=std::max(1u,std::min(source_w,192u*source_w/largest));
        const auto h=std::max(1u,std::min(source_h,192u*source_h/largest));
        std::vector<std::byte> pixels(static_cast<std::size_t>(w)*h*3);
        config.options.use_scaling=1;
        config.options.scaled_width=static_cast<int>(w);config.options.scaled_height=static_cast<int>(h);
        config.output.colorspace=MODE_RGB;config.output.is_external_memory=1;
        config.output.u.RGBA.rgba=reinterpret_cast<std::uint8_t*>(pixels.data());
        config.output.u.RGBA.stride=static_cast<int>(w*3);config.output.u.RGBA.size=pixels.size();
        if(WebPDecode(input,in.size(),&config)!=VP8_STATUS_OK||
            config.output.width!=static_cast<int>(w)||config.output.height!=static_cast<int>(h))
            throw std::runtime_error("Scaled WebP decode failed");
        emit_rgb(w,h,pixels,sink);return 1;
    }
    if(codec==20){
        const auto* input=reinterpret_cast<const std::uint8_t*>(in.data());
        WebPBitstreamFeatures features{};
        if(WebPGetFeatures(input,in.size(),&features)!=VP8_STATUS_OK||features.has_animation||
            features.width<=0||features.height<=0)throw std::runtime_error("Invalid static WebP color source");
        const auto w=static_cast<unsigned>(features.width),h=static_cast<unsigned>(features.height);
        if(!media::valid_analysis_geometry(w,h))throw std::runtime_error("WebP color raster budget");
        const auto tag=[&](std::size_t at,std::string_view s){
            return at<=in.size()&&s.size()<=in.size()-at&&
                std::string_view(reinterpret_cast<const char*>(in.data()+at),s.size())==s;
        };
        if(in.size()<12||!tag(0,"RIFF")||!tag(8,"WEBP")||
            typed::integer(in,4,4,true)+8!=in.size())throw std::runtime_error("Invalid WebP RIFF extent");
        std::span<const std::byte> icc;
        for(std::size_t at=12;at<in.size();){
            if(in.size()-at<8)throw std::runtime_error("Truncated WebP chunk");
            const auto n=typed::integer(in,at+4,4,true);
            if(n+(n&1u)>in.size()-at-8)throw std::runtime_error("Invalid WebP chunk size");
            if(tag(at,"ICCP")){
                if(!icc.empty()||n<132||n>4u*1024u*1024u)throw std::runtime_error("Invalid WebP ICC extent");
                icc=in.subspan(at+8,static_cast<std::size_t>(n));
            }
            at+=8+static_cast<std::size_t>(n+(n&1u));
        }
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w)*h*4);
        if(!WebPDecodeRGBAInto(input,in.size(),rgba.data(),rgba.size(),features.width*4))
            throw std::runtime_error("WebP RGBA decode failed");
#ifndef MEDIA_PROFESSIONAL_CODECS
        // Use the Windows color engine with the actual embedded RGB profile.
        // Keep the decoded straight alpha independently of WIC color conversion.
        struct ComScope {
            ComScope(){managed::check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Initialize WebP color COM");}
            ~ComScope(){CoUninitialize();}
        };
        std::optional<ComScope> com;
        managed::ComPtr<IWICImagingFactory> factory;
        managed::ComPtr<IWICBitmap> bitmap;
        managed::ComPtr<IWICColorContext> source_context,destination_context;
        managed::ComPtr<IWICColorTransform> transform;
        if(!icc.empty()){
            const auto info=media::color::validate_icc(icc);
            if(!media::color::signature_is(info.color_space,"RGB "))
                throw std::runtime_error("WebP ICC requires RGB device samples");
            if(rgba.size()>std::numeric_limits<UINT>::max())throw std::runtime_error("WebP color bitmap extent");
            com.emplace();
            managed::check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(factory.GetAddressOf())),"Create WebP color factory");
            managed::check(factory->CreateBitmapFromMemory(w,h,GUID_WICPixelFormat32bppRGBA,
                w*4,static_cast<UINT>(rgba.size()),rgba.data(),bitmap.GetAddressOf()),"Create WebP color source");
            managed::check(factory->CreateColorContext(source_context.GetAddressOf()),"Create WebP ICC context");
            managed::check(source_context->InitializeFromMemory(reinterpret_cast<const BYTE*>(icc.data()),
                static_cast<UINT>(icc.size())),"Read embedded WebP ICC");
            managed::check(factory->CreateColorContext(destination_context.GetAddressOf()),"Create WebP sRGB context");
            managed::check(destination_context->InitializeFromExifColorSpace(1),"Initialize WebP sRGB");
            managed::check(factory->CreateColorTransformer(transform.GetAddressOf()),"Create WebP ICC transform");
            managed::check(transform->Initialize(bitmap.Get(),source_context.Get(),destination_context.Get(),
                GUID_WICPixelFormat64bppRGBA),"Initialize WebP ICC transform");
        }
#endif
        const auto stride=static_cast<std::size_t>(w)*4;
        const auto rows=std::min(h,std::max(1u,static_cast<unsigned>(typed::Limits{}.chunk_bytes/(stride*sizeof(double)))));
        const typed::Page page{0,w,h,4,64,3,2,1,true,{2},1,icc.empty()?typed::ColorDomain::assumed_srgb:typed::ColorDomain::icc_srgb};
        for(unsigned y=0;y<h;){
            const auto take=std::min(rows,h-y);
            const auto n=static_cast<std::size_t>(w)*take;
            std::vector<double> precise(n*4);
            if(icc.empty()){
                for(std::size_t i=0;i<n;++i){
                    const auto at=(static_cast<std::size_t>(y)*w+i)*4;
                    for(unsigned c=0;c<4;++c)precise[i*4+c]=rgba[at+c]/255.;
                }
            }
#ifdef MEDIA_PROFESSIONAL_CODECS
            else{
                std::vector<media::sequence::Pixel> p(n);
                for(std::size_t i=0;i<n;++i){
                    const auto at=(static_cast<std::size_t>(y)*w+i)*4;
                    p[i]={static_cast<std::uint16_t>(rgba[at]*257u),static_cast<std::uint16_t>(rgba[at+1]*257u),
                        static_cast<std::uint16_t>(rgba[at+2]*257u),static_cast<std::uint16_t>(rgba[at+3]*257u)};
                }
                professional_still::project_icc(p,icc,{},precise);
            }
#else
            else{
                std::vector<std::uint16_t> converted(n*4);
                const WICRect rect{0,static_cast<INT>(y),static_cast<INT>(w),static_cast<INT>(take)};
                managed::check(transform->CopyPixels(&rect,w*8,static_cast<UINT>(converted.size()*sizeof(std::uint16_t)),
                    reinterpret_cast<BYTE*>(converted.data())),"Transform WebP ICC rows");
                for(std::size_t i=0;i<n;++i){
                    for(unsigned c=0;c<3;++c)precise[i*4+c]=converted[i*4+c]/65535.;
                    precise[i*4+3]=rgba[(static_cast<std::size_t>(y)*w+i)*4+3]/255.;
                }
            }
#endif
            sink(page,typed::Region{0,y,w,take},std::as_bytes(std::span<const double>(precise)));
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
#ifdef MEDIA_PROFESSIONAL_CODECS
    if(codec==21){
        decode_extended_image(in,[&](unsigned w,unsigned h,std::span<const std::byte> pixels){
            const typed::Page page{0,w,h,4,16,1,2,1,true,{2},1};
            const auto stride=static_cast<std::size_t>(w)*8;
            const auto rows=static_cast<unsigned>(typed::Limits{}.chunk_bytes/stride);
            if(!rows||pixels.size()!=stride*h)throw std::runtime_error("Extended RGBA16 extent");
            for(unsigned y=0;y<h;){
                const auto n=std::min(rows,h-y);
                sink(page,typed::Region{0,y,w,n},pixels.subspan(static_cast<std::size_t>(y)*stride,n*stride));
                y+=n;
            }
        });
        return 1;
    }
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
            const typed::Page page{0,w,h,4,64,3,2,1,true,{2},1,static_cast<typed::ColorDomain>(domain)};
            const auto stride=static_cast<std::size_t>(w)*4;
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
        if(in.size()<12||std::string_view(reinterpret_cast<const char*>(in.data()),4)!="RIFF"||
            std::string_view(reinterpret_cast<const char*>(in.data()+8),4)!="WEBP"||
            typed::integer(in,4,4,true)+8!=in.size())throw std::runtime_error("Invalid WebP RIFF extent");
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
