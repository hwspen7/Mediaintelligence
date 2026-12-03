#include "image_decode.hpp"
#include "image_processing/raw_signature.hpp"
#ifdef MEDIA_EXTENDED_CODECS
#include "extended_image.hpp"
#include "raw_decode.hpp"
#include "../image_workers/modern_image.hpp"
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "../image_workers/wic_orientation.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <string_view>
namespace {
using Microsoft::WRL::ComPtr;
void check(HRESULT result,const char* message){if(FAILED(result))throw std::runtime_error(std::string(message)+" (HRESULT "+std::to_string(static_cast<unsigned long>(result))+")");}
struct Com {
    Com(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Initialize decoder COM");}
    ~Com(){CoUninitialize();}
};
}
media::DecodedDimensions decode_image_rgb(std::span<const std::byte> input,std::span<std::byte> output){
    if(input.empty()||input.size()>media::bmp_ipc_limit||output.empty()||output.size()>media::bmp_ipc_limit)
        throw std::invalid_argument("Image buffer exceeds policy");
    const std::string_view data(reinterpret_cast<const char*>(input.data()),input.size());
    const auto has=[&](std::size_t offset,std::string_view value){
        return offset<=data.size()&&value.size()<=data.size()-offset&&data.substr(offset,value.size())==value;
    };
    const auto byte=[&](std::size_t at){return std::to_integer<unsigned>(input[at]);};
    if(media::is_raw_candidate(input)){
#ifdef MEDIA_EXTENDED_CODECS
        return media_worker::decode_raw_image(input,output);
#else
        throw std::runtime_error("Camera RAW requires the extended decoder build");
#endif
    }
#ifdef MEDIA_EXTENDED_CODECS
    if(media_worker::modern_image_kind(input)!=media_worker::ModernImageKind::none)
        return media_worker::decode_modern_rgb(input,output);
#endif
    const CLSID* codec=nullptr;
    const char* format="image";
    // Explicit Microsoft codec CLSIDs; extension-based discovery and arbitrary
    // installed third-party decoder activation remain disabled.
    constexpr CLSID webp_codec{0x7693e886,0x51c9,0x4070,{0x84,0x19,0x9f,0x70,0x73,0x8e,0xc8,0xfa}};
    constexpr CLSID heif_codec{0xe9a4a80a,0x44fe,0x4de4,{0x89,0x71,0x71,0x50,0xb1,0x0a,0x51,0x99}};
    if(has(0,"BM")){
        // Do not route a malformed strict 24-bit BMP around its validator.
        if(input.size()>=54&&byte(14)==40&&!byte(15)&&!byte(16)&&!byte(17)&&byte(28)==24&&!byte(29)&&
           !byte(30)&&!byte(31)&&!byte(32)&&!byte(33)&&byte(10)==54&&!byte(11)&&!byte(12)&&!byte(13))
            return media::decode_bmp_rgb(input,output);
        codec=&CLSID_WICBmpDecoder;format="BMP";
    }else if(has(0,std::string_view("\x89PNG\r\n\x1a\n",8))){
        codec=&CLSID_WICPngDecoder;format="PNG";
    }else if(input.size()>=3&&byte(0)==255&&byte(1)==216&&byte(2)==255){
        codec=&CLSID_WICJpegDecoder;format="JPEG";
    }else if(has(0,"GIF87a")||has(0,"GIF89a")){
        codec=&CLSID_WICGifDecoder;format="GIF";
    }else if(has(0,std::string_view("II\x2a\x00",4))||has(0,std::string_view("MM\x00\x2a",4))){
        codec=&CLSID_WICTiffDecoder;format="TIFF";
    }else if(has(0,std::string_view("\x00\x00\x01\x00",4))){
        codec=&CLSID_WICIcoDecoder;format="ICO";
    }else if(has(0,std::string_view("II\xbc\x01",4))){
        codec=&CLSID_WICWmpDecoder;format="JPEG XR";
    }else if(has(0,"RIFF")&&has(8,"WEBP")){
        codec=&webp_codec;format="WebP";
    }else if(input.size()>=16&&has(4,"ftyp")){
        const auto box=(byte(0)<<24)|(byte(1)<<16)|(byte(2)<<8)|byte(3);
        if(box>=16&&box<=input.size()&&box<=4096){
            constexpr std::array<std::string_view,10> brands{"heic","heix","hevc","hevx","heim","heis","mif1","msf1","avif","avis"};
            const auto recognized=[&](std::size_t at){
                return std::find(brands.begin(),brands.end(),data.substr(at,4))!=brands.end();
            };
            bool match=recognized(8);
            for(std::size_t at=16;!match&&at+4<=box;at+=4)match=recognized(at);
            if(match){codec=&heif_codec;format="HEIF/AVIF";}
        }
    }
    // PNG native readers may expose only the default frame of APNG. Reject
    // animation rather than report still-image metrics as complete evidence.
    if(codec==&CLSID_WICPngDecoder){
        for(std::size_t at=8;at+12<=input.size();){
            const auto chunk=(byte(at)<<24)|(byte(at+1)<<16)|(byte(at+2)<<8)|byte(at+3);
            if(chunk>input.size()-at-12)throw std::runtime_error("Invalid PNG chunk extent");
            if(has(at+4,"acTL"))throw std::runtime_error("Animated PNG requires frame-aware analysis");
            if(has(at+4,"IEND"))break;
            at+=static_cast<std::size_t>(chunk)+12;
        }
    }
#ifdef MEDIA_EXTENDED_CODECS
    if(codec==&webp_codec)return media_worker::decode_extended_image(input,output);
#endif
    if(!codec){
#ifdef MEDIA_EXTENDED_CODECS
        return media_worker::decode_extended_image(input,output);
#else
        throw std::invalid_argument("Unsupported image format: no trusted native decoder route");
#endif
    }
    // Keep the input writable for the WIC stream API, but never expose paths.
    std::vector<std::byte> copy(input.begin(),input.end());
    Com com;
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.GetAddressOf())),
        "Create image factory");
    ComPtr<IWICStream> stream;
    check(factory->CreateStream(stream.GetAddressOf()),"Create image stream");
    check(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(copy.data()),static_cast<DWORD>(copy.size())),
        "Initialize image stream");
    ComPtr<IWICBitmapDecoder> decoder;
    const auto created=CoCreateInstance(*codec,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(decoder.GetAddressOf()));
    if(FAILED(created)){
#ifdef MEDIA_EXTENDED_CODECS
        if(codec==&webp_codec||codec==&heif_codec)return media_worker::decode_extended_image(input,output);
#endif
        throw std::runtime_error(std::string(format)+" decoder unavailable (HRESULT "+std::to_string(static_cast<unsigned long>(created))+")");
    }
    check(decoder->Initialize(stream.Get(),WICDecodeMetadataCacheOnDemand),"Initialize image codec");
    UINT count{};
    check(decoder->GetFrameCount(&count),"Read frame count");
    if(count!=1)throw std::runtime_error("Multi-frame image requires a frame-aware analysis engine");
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0,frame.GetAddressOf()),"Open image frame");
    IWICBitmapSource* pixels=frame.Get();
    ComPtr<IWICBitmapFlipRotator> oriented;
    const auto orientation=media_worker::wic_orientation(frame.Get());
    if(orientation>1){
        check(factory->CreateBitmapFlipRotator(oriented.GetAddressOf()),"Create EXIF transform");
        check(oriented->Initialize(frame.Get(),media_worker::wic_transform(orientation)),"Apply EXIF orientation");
        pixels=oriented.Get();
    }
    UINT w{},h{};
    check(pixels->GetSize(&w,&h),"Read oriented image dimensions");
    const auto bytes=static_cast<std::uint64_t>(w)*h*3;
    if(!w||!h||w>8192||h>8192||bytes>output.size()||bytes>media::bmp_ipc_limit)
        throw std::runtime_error("Image dimensions or output exceed policy");
    ComPtr<IWICFormatConverter> converter;
    check(factory->CreateFormatConverter(converter.GetAddressOf()),"Create RGB converter");
    check(converter->Initialize(pixels,GUID_WICPixelFormat24bppRGB,WICBitmapDitherTypeNone,
        nullptr,0,WICBitmapPaletteTypeCustom),"Convert image to RGB");
    check(converter->CopyPixels(nullptr,w*3,static_cast<UINT>(bytes),reinterpret_cast<BYTE*>(output.data())),
        "Decode image pixels");
    return {w,h,static_cast<std::size_t>(bytes)};
}
