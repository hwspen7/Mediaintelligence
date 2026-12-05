#pragma once
#include "video_stream.hpp"
#include "image_processing/native_tiff.hpp"
#include "image_processing/bmp_decode.hpp"
#include "color_managed_decode.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <string_view>
#include <cstring>
#include <iterator>

namespace media_worker::wic_streaming {
using Microsoft::WRL::ComPtr;
inline void check(HRESULT result,const char* message){
    if(FAILED(result))throw std::runtime_error(message);
}
struct Com {
    Com(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Initialize streaming image COM");}
    ~Com(){CoUninitialize();}
};
// The host sees full-resolution RGB8 rows, not an implicit thumbnail.
// Original high-depth samples use the separate typed sample domain.
template<class Read,class Sink>
std::uint32_t decode(HANDLE handle,std::uint64_t length,Read&& read,Sink&& sink,bool managed_mode=false,bool native_jxr=false,bool native_png=false,bool precise_managed=false,bool allow_missing=false,bool display_scaled=false){
    namespace typed=media::native_tiff;
    if(length<12||length>1024ull*1024*1024)throw std::runtime_error("Streaming image source extent");
    std::array<std::byte,12> header{};read(0,header);
    const std::array png{std::byte{0x89},std::byte{0x50},std::byte{0x4e},std::byte{0x47},
        std::byte{0x0d},std::byte{0x0a},std::byte{0x1a},std::byte{0x0a}};
    const bool is_png=std::equal(png.begin(),png.end(),header.begin());
    const bool is_jpeg=header[0]==std::byte{0xff}&&header[1]==std::byte{0xd8}&&header[2]==std::byte{0xff};
    const bool is_jxr=header[0]==std::byte{'I'}&&header[1]==std::byte{'I'}&&
        header[2]==std::byte{0xbc}&&header[3]==std::byte{1};
    const std::string_view sig(reinterpret_cast<const char*>(header.data()),6);
    const bool is_gif=sig=="GIF87a"||sig=="GIF89a";
    const bool is_tiff=(header[0]==std::byte{'I'}&&header[1]==std::byte{'I'}&&header[2]==std::byte{42}&&header[3]==std::byte{})||
        (header[0]==std::byte{'M'}&&header[1]==std::byte{'M'}&&header[2]==std::byte{}&&header[3]==std::byte{42});
    const bool is_bmp=header[0]==std::byte{'B'}&&header[1]==std::byte{'M'};
    if(!is_png&&!is_jpeg&&!is_jxr&&!is_gif&&!(managed_mode&&is_tiff)&&!(display_scaled&&(is_tiff||is_bmp)))
        throw std::runtime_error("Unsupported streaming WIC still");
    if(managed_mode&&!is_png&&!is_jpeg&&!is_tiff)throw std::runtime_error("Unsupported streaming ICC codec");
    if(native_jxr&&!is_jxr)throw std::runtime_error("Native JPEG XR source signature");
    if(native_png&&!is_png)throw std::runtime_error("Native PNG source signature");
    bool high_png=false;
    if(native_png){
        if(length<33)throw std::runtime_error("Incomplete PNG IHDR");
        std::array<std::byte,17> ihdr{};read(8,ihdr);
        if(typed::integer(ihdr,0,4,false)!=13||
            std::string_view(reinterpret_cast<const char*>(ihdr.data()+4),4)!="IHDR")
            throw std::runtime_error("Invalid PNG IHDR");
        high_png=ihdr[16]==std::byte{16};
    }
    // WIC can return concealed or partially decoded images for truncated
    // streams. Require complete container termination before any evidence.
    if(is_jpeg){
        std::array<std::byte,2> tail{};read(length-2,tail);
        if(tail[0]!=std::byte{0xff}||tail[1]!=std::byte{0xd9})throw std::runtime_error("Missing JPEG EOI");
    }
    if(is_gif){
        std::array<std::byte,1> tail{};read(length-1,tail);
        if(tail[0]!=std::byte{0x3b})throw std::runtime_error("Missing GIF trailer");
    }
    if(is_png){
        std::uint64_t at=8;
        bool ended=false;
        for(unsigned chunks=0;at<length&&chunks<1048576;++chunks){
            std::array<std::byte,8> chunk{};
            if(length-at<12)throw std::runtime_error("Truncated PNG chunk");
            read(at,chunk);
            const auto n=typed::integer(chunk,0,4,false);
            if(n>0x7fffffffu||n>length-at-12)throw std::runtime_error("Invalid PNG chunk size");
            const std::string_view type(reinterpret_cast<const char*>(chunk.data()+4),4);
            if(type=="acTL"||type=="fcTL"||type=="fdAT")throw std::runtime_error("APNG requires sequence analysis");
            if(display_scaled&&(type=="iCCP"||type=="gAMA"||type=="cHRM"||type=="tRNS"||type=="eXIf"))
                throw std::runtime_error("PNG requires native color or alpha preview");
            at+=n+12;
            if(type=="IEND"){if(n||at!=length)throw std::runtime_error("Invalid PNG end");ended=true;break;}
        }
        if(!ended)throw std::runtime_error("Missing PNG end");
    }
    HANDLE duplicate{};
    if(!DuplicateHandle(GetCurrentProcess(),handle,GetCurrentProcess(),&duplicate,0,FALSE,DUPLICATE_SAME_ACCESS))
        throw std::runtime_error("Duplicate read-only image handle");
    struct Guard{HANDLE h;~Guard(){if(h)CloseHandle(h);}} guard{duplicate};
    auto source=std::make_shared<FileSource>(duplicate,length);guard.h=nullptr;
    Com com;
    ComPtr<IStream> stream;stream.Attach(new VideoStream(source));
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(factory.GetAddressOf())),"Create streaming image factory");
    ComPtr<IWICBitmapDecoder> decoder;
    const auto& clsid=is_png?CLSID_WICPngDecoder:is_jxr?CLSID_WICWmpDecoder:is_gif?CLSID_WICGifDecoder:is_tiff?CLSID_WICTiffDecoder:is_bmp?CLSID_WICBmpDecoder:CLSID_WICJpegDecoder;
    check(CoCreateInstance(clsid,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(decoder.GetAddressOf())),
        "Create allowlisted streaming codec");
    check(decoder->Initialize(stream.Get(),WICDecodeMetadataCacheOnDemand),"Initialize streaming codec");
    UINT count=0;check(decoder->GetFrameCount(&count),"Read image frame count");
    if(count!=1)throw std::runtime_error("Streaming RGB requires one frame");
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0,frame.GetAddressOf()),"Read image frame");
    UINT w=0,h=0;check(frame->GetSize(&w,&h),"Read image geometry");
    if(!media::valid_analysis_geometry(w,h))
        throw std::runtime_error("Streaming RGB pixel budget");
    if(display_scaled){
        if(managed::orientation(frame.Get(),is_jpeg,is_tiff)!=1)
            throw std::runtime_error("Oriented image requires native review");
        WICPixelFormatGUID format{};
        check(frame->GetPixelFormat(&format),"Read display source format");
        if(format!=GUID_WICPixelFormat24bppRGB&&format!=GUID_WICPixelFormat24bppBGR&&
            format!=GUID_WICPixelFormat32bppBGR&&format!=GUID_WICPixelFormat8bppGray)
            throw std::runtime_error("Non-opaque or high-depth source requires native review");
        // An explicit profile is not ignored. Only untagged or EXIF sRGB
        // sources qualify for this low-cost, display-only projection.
        UINT contexts=0;
        const auto color_status=frame->GetColorContexts(0,nullptr,&contexts);
        if(FAILED(color_status)&&color_status!=WINCODEC_ERR_UNSUPPORTEDOPERATION)
            check(color_status,"Read display color metadata");
        if(contexts){
            const auto context=managed::source_context(factory.Get(),frame.Get());
            WICColorContextType type{};check(context->GetType(&type),"Read display color context");
            UINT space=0;
            if(type!=WICColorContextExifColorSpace||FAILED(context->GetExifColorSpace(&space))||space!=1)
                throw std::runtime_error("Profiled image requires native color review");
        }
        const auto largest=std::max(w,h);
        const auto target_w=std::max(1u,std::min(w,192u*w/largest));
        const auto target_h=std::max(1u,std::min(h,192u*h/largest));
        ComPtr<IWICBitmapScaler> scaler;
        check(factory->CreateBitmapScaler(scaler.GetAddressOf()),"Create display scaler");
        check(scaler->Initialize(frame.Get(),target_w,target_h,WICBitmapInterpolationModeFant),"Scale display bitmap");
        ComPtr<IWICFormatConverter> converter;
        check(factory->CreateFormatConverter(converter.GetAddressOf()),"Create display RGB converter");
        check(converter->Initialize(scaler.Get(),GUID_WICPixelFormat24bppRGB,WICBitmapDitherTypeNone,
            nullptr,0,WICBitmapPaletteTypeCustom),"Convert display RGB");
        std::vector<std::byte> pixels(static_cast<std::size_t>(target_w)*target_h*3);
        check(converter->CopyPixels(nullptr,target_w*3,static_cast<UINT>(pixels.size()),
            reinterpret_cast<BYTE*>(pixels.data())),"Read bounded scaled RGB");
        const typed::Page page{0,target_w,target_h,3,8,1,2,1,true,{},0};
        sink(page,typed::Region{0,0,target_w,target_h},std::span<const std::byte>(pixels));
        return 1;
    }
    if(native_jxr||high_png){
        WICPixelFormatGUID format{};
        check(frame->GetPixelFormat(&format),"JPEG XR decoded pixel type");
        struct Layout{const GUID* guid;unsigned channels,bits,sample_format,padded,alpha;bool bgr;};
        // Direct CopyPixels at the decoder's own pixel type. Do not ask
        // WIC to quantize or reconstruct higher precision from RGB8.
        const Layout layouts[]{
            {&GUID_WICPixelFormat8bppGray,1,8,1,1,0,false},
            {&GUID_WICPixelFormat16bppGray,1,16,1,1,0,false},
            {&GUID_WICPixelFormat16bppGrayHalf,1,16,3,1,0,false},
            {&GUID_WICPixelFormat32bppGrayFloat,1,32,3,1,0,false},
            {&GUID_WICPixelFormat16bppGrayFixedPoint,1,16,2,1,0,false},
            {&GUID_WICPixelFormat32bppGrayFixedPoint,1,32,2,1,0,false},
            {&GUID_WICPixelFormat24bppRGB,3,8,1,3,0,false},
            {&GUID_WICPixelFormat24bppBGR,3,8,1,3,0,true},
            {&GUID_WICPixelFormat32bppRGB,3,8,1,4,0,false},
            {&GUID_WICPixelFormat32bppBGR,3,8,1,4,0,true},
            {&GUID_WICPixelFormat32bppRGBA,4,8,1,4,2,false},
            {&GUID_WICPixelFormat32bppBGRA,4,8,1,4,2,true},
            {&GUID_WICPixelFormat32bppPRGBA,4,8,1,4,1,false},
            {&GUID_WICPixelFormat32bppPBGRA,4,8,1,4,1,true},
            {&GUID_WICPixelFormat48bppRGB,3,16,1,3,0,false},
            {&GUID_WICPixelFormat48bppBGR,3,16,1,3,0,true},
            {&GUID_WICPixelFormat64bppRGB,3,16,1,4,0,false},
            {&GUID_WICPixelFormat64bppRGBA,4,16,1,4,2,false},
            {&GUID_WICPixelFormat64bppBGRA,4,16,1,4,2,true},
            {&GUID_WICPixelFormat64bppPRGBA,4,16,1,4,1,false},
            {&GUID_WICPixelFormat64bppPBGRA,4,16,1,4,1,true},
            {&GUID_WICPixelFormat48bppRGBHalf,3,16,3,3,0,false},
            {&GUID_WICPixelFormat64bppRGBHalf,3,16,3,4,0,false},
            {&GUID_WICPixelFormat64bppRGBAHalf,4,16,3,4,2,false},
            {&GUID_WICPixelFormat64bppPRGBAHalf,4,16,3,4,1,false},
            {&GUID_WICPixelFormat96bppRGBFloat,3,32,3,3,0,false},
            {&GUID_WICPixelFormat128bppRGBFloat,3,32,3,4,0,false},
            {&GUID_WICPixelFormat128bppRGBAFloat,4,32,3,4,2,false},
            {&GUID_WICPixelFormat128bppPRGBAFloat,4,32,3,4,1,false},
            {&GUID_WICPixelFormat48bppRGBFixedPoint,3,16,2,3,0,false},
            {&GUID_WICPixelFormat48bppBGRFixedPoint,3,16,2,3,0,true},
            {&GUID_WICPixelFormat64bppRGBFixedPoint,3,16,2,4,0,false},
            {&GUID_WICPixelFormat64bppRGBAFixedPoint,4,16,2,4,2,false},
            {&GUID_WICPixelFormat64bppBGRAFixedPoint,4,16,2,4,2,true},
            {&GUID_WICPixelFormat96bppRGBFixedPoint,3,32,2,3,0,false},
            {&GUID_WICPixelFormat128bppRGBFixedPoint,3,32,2,4,0,false},
            {&GUID_WICPixelFormat128bppRGBAFixedPoint,4,32,2,4,2,false}
        };
        const auto* found=std::find_if(std::begin(layouts),std::end(layouts),[&](const Layout& item){return IsEqualGUID(format,*item.guid)!=0;});
        if(found==std::end(layouts))throw std::runtime_error("Packed or non-RGB native layout requires a separate representation");
        const auto& f=*found;
        if(high_png&&(f.bits!=16||f.sample_format!=1))throw std::runtime_error("PNG16 decoder did not preserve 16-bit codes");
        const auto bytes=f.bits/8;
        const auto source_stride=w*f.padded*bytes,target_stride=w*f.channels*bytes;
        const auto rows=std::min(h,4u*1024u*1024u/std::max(source_stride,target_stride));
        if(!rows)throw std::runtime_error("JPEG XR native row budget");
        std::vector<std::byte> original(static_cast<std::size_t>(rows)*source_stride),ordered(static_cast<std::size_t>(rows)*target_stride);
        typed::Page page{0,w,h,f.channels,f.bits,f.sample_format,f.channels==1?1u:2u,1,true,{},f.alpha?1u:0u};
        if(f.alpha)page.extra[0]=static_cast<std::uint16_t>(f.alpha);
        for(unsigned y=0;y<h;){
            const auto take=std::min(rows,h-y);
            const WICRect rect{0,static_cast<INT>(y),static_cast<INT>(w),static_cast<INT>(take)};
            check(frame->CopyPixels(&rect,source_stride,take*source_stride,reinterpret_cast<BYTE*>(original.data())),
                "Read native JPEG XR samples");
            const auto n=static_cast<std::size_t>(w)*take;
            for(std::size_t i=0;i<n;++i)for(unsigned c=0;c<f.channels;++c){
                const auto input_channel=f.bgr&&c<3?2u-c:c;
                std::memcpy(ordered.data()+(i*f.channels+c)*bytes,original.data()+(i*f.padded+input_channel)*bytes,bytes);
            }
            sink(page,typed::Region{0,y,w,take},std::span<const std::byte>(ordered).first(static_cast<std::size_t>(take)*target_stride));
            y+=take;
        }
        return 1;
    }
    if(precise_managed){
        std::vector<double> rgb(static_cast<std::size_t>(w)*h*4);
        unsigned domain=0;
        const auto d=managed::convert(factory.Get(),frame.Get(),w,h,is_jpeg,is_tiff,{},rgb,allow_missing,&domain);
        if(!media::valid_analysis_geometry(d.width,d.height)||d.bytes/3*4!=rgb.size()||!domain)
            throw std::runtime_error("Precise managed WIC extent");
        const auto stride=static_cast<std::size_t>(d.width)*4;
        const auto rows=static_cast<unsigned>(typed::Limits{}.chunk_bytes/(stride*sizeof(double)));
        if(!rows)throw std::runtime_error("Precise managed row budget");
        const typed::Page page{0,d.width,d.height,4,64,3,2,1,true,{2},1,static_cast<typed::ColorDomain>(domain)};
        for(unsigned y=0;y<d.height;){
            const auto take=std::min(rows,d.height-y);
            sink(page,typed::Region{0,y,d.width,take},std::as_bytes(std::span<const double>(rgb).subspan(static_cast<std::size_t>(y)*stride,take*stride)));
            y+=take;
        }
        return 1;
    }
    if(managed_mode){
        std::vector<std::byte> rgb(static_cast<std::size_t>(w)*h*3);
        const auto d=managed::convert(factory.Get(),frame.Get(),w,h,is_jpeg,is_tiff,rgb);
        if(!media::valid_analysis_geometry(d.width,d.height)||d.bytes!=rgb.size())
            throw std::runtime_error("Managed WIC output extent");
        const auto stride=static_cast<std::size_t>(d.width)*3;
        const auto rows=static_cast<unsigned>(typed::Limits{}.chunk_bytes/stride);
        const typed::Page page{0,d.width,d.height,3,8,1,2,1,true,{},0};
        for(unsigned y=0;y<d.height;){
            const auto take=std::min(rows,d.height-y);
            sink(page,typed::Region{0,y,d.width,take},std::span<const std::byte>(rgb).subspan(static_cast<std::size_t>(y)*stride,take*stride));
            y+=take;
        }
        return 1;
    }
    ComPtr<IWICFormatConverter> converter;
    check(factory->CreateFormatConverter(converter.GetAddressOf()),"Create streaming RGB converter");
    check(converter->Initialize(frame.Get(),GUID_WICPixelFormat24bppRGB,WICBitmapDitherTypeNone,
        nullptr,0,WICBitmapPaletteTypeCustom),"Initialize streaming RGB converter");
    const auto stride=w*3;
    const auto rows=std::min(h,4u*1024u*1024u/stride);
    std::vector<std::byte> pixels(static_cast<std::size_t>(rows)*stride);
    const typed::Page page{0,w,h,3,8,1,2,1,true,{},0};
    for(UINT y=0;y<h;){
        const auto take=std::min(rows,h-y);
        const WICRect rect{0,static_cast<INT>(y),static_cast<INT>(w),static_cast<INT>(take)};
        check(converter->CopyPixels(&rect,stride,take*stride,reinterpret_cast<BYTE*>(pixels.data())),
            "Read complete RGB scanline block");
        sink(page,typed::Region{0,y,w,take},std::span<const std::byte>(pixels).first(take*stride));
        y+=take;
    }
    return 1;
}
}
