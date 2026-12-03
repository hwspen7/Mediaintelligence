#pragma once
#include "video_stream.hpp"
#include "image_processing/native_tiff.hpp"
#include "image_processing/bmp_decode.hpp"
#include "color_managed_decode.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <string_view>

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
std::uint32_t decode(HANDLE handle,std::uint64_t length,Read&& read,Sink&& sink,bool managed_mode=false){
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
    if(!is_png&&!is_jpeg&&!is_jxr&&!is_gif&&!(managed_mode&&is_tiff))
        throw std::runtime_error("Unsupported streaming WIC still");
    if(managed_mode&&!is_png&&!is_jpeg&&!is_tiff)throw std::runtime_error("Unsupported streaming ICC codec");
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
    const auto& clsid=is_png?CLSID_WICPngDecoder:is_jxr?CLSID_WICWmpDecoder:is_gif?CLSID_WICGifDecoder:is_tiff?CLSID_WICTiffDecoder:CLSID_WICJpegDecoder;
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
