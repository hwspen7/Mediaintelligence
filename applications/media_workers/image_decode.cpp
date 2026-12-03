#include "image_decode.hpp"
#include "image_processing/apng_sequence.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <webp/decode.h>
#include "svg_decode.hpp"
#include "color_managed_decode.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "professional_still_decode.hpp"
#endif
#include <algorithm>
#include <array>
#include <stdexcept>
namespace {
using Microsoft::WRL::ComPtr;
void check(HRESULT result,const char* message){
    if(FAILED(result))throw std::runtime_error(std::string(message)+" (HRESULT "+
        std::to_string(static_cast<unsigned long>(result))+")");
}
struct Com {
    Com(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Initialize decoder COM");}
    ~Com(){CoUninitialize();}
};
}
media::DecodedDimensions decode_image_rgb(std::span<const std::byte> input,std::span<std::byte> output,bool color_managed){
    if(input.empty()||input.size()>media::bmp_ipc_limit||output.empty()||output.size()>media::bmp_ipc_limit)
        throw std::invalid_argument("Image buffer exceeds policy");
#ifdef MEDIA_PROFESSIONAL_CODECS
    const bool heif=media_worker::professional_still::is_heif(input);
    const bool jxl=media_worker::professional_still::is_jxl(input);
    if(heif||jxl){
        HANDLE token{};
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))
            throw std::runtime_error("Professional image requires AppContainer");
        DWORD container{},size{};
        const auto ok=GetTokenInformation(token,TokenIsAppContainer,&container,sizeof(container),&size);
        CloseHandle(token);
        if(!ok||!container)throw std::runtime_error("Professional image requires AppContainer");
        return heif?media_worker::professional_still::heif(input,output,color_managed):
            media_worker::professional_still::jxl(input,output,color_managed);
    }
#endif
    // XML is accepted only through the sanitizer and only in an AppContainer.
    std::size_t xml_offset=0;
    if(input.size()>=3&&input[0]==std::byte{0xef}&&input[1]==std::byte{0xbb}&&input[2]==std::byte{0xbf})
        xml_offset=3;
    while(xml_offset<input.size()&&(input[xml_offset]==std::byte{' '}||input[xml_offset]==std::byte{'\n'}||
        input[xml_offset]==std::byte{'\r'}||input[xml_offset]==std::byte{'\t'}))++xml_offset;
    if(xml_offset<input.size()&&input[xml_offset]==std::byte{'<'}){
        if(color_managed)throw std::runtime_error("Embedded ICC mode does not accept SVG");
        HANDLE token{};
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))
            throw std::runtime_error("SVG requires AppContainer");
        DWORD container{},size{};
        const auto ok=GetTokenInformation(token,TokenIsAppContainer,&container,sizeof(container),&size);
        CloseHandle(token);
        if(!ok||!container)throw std::runtime_error("SVG requires AppContainer");
        Com com;
        return media_worker::svg::render(input,output);
    }
    constexpr std::array png{std::byte{0x89},std::byte{0x50},std::byte{0x4e},std::byte{0x47},
        std::byte{0x0d},std::byte{0x0a},std::byte{0x1a},std::byte{0x0a}};
    if(input.size()>=2&&input[0]==std::byte{0x42}&&input[1]==std::byte{0x4d}){
        if(color_managed)throw std::runtime_error("Embedded ICC mode does not accept BMP");
        return media::decode_bmp_rgb(input,output);
    }
    const bool is_png=input.size()>=png.size()&&std::equal(png.begin(),png.end(),input.begin());
    if(is_png){
        // WIC can expose only the PNG default image for APNG. Reject sequence
        // control chunks before invoking the single-frame RGB path.
        std::size_t pos=png.size();
        while(pos<input.size()){
            if(input.size()-pos<12)throw std::runtime_error("Truncated PNG chunk");
            const auto length=media::sequence::apng_detail::be(input,pos);
            if(length>0x7fffffffu||length>input.size()-pos-12)
                throw std::runtime_error("Invalid PNG chunk extent");
            const std::string_view kind(reinterpret_cast<const char*>(input.data()+pos+4),4);
            if(kind=="acTL"||kind=="fcTL"||kind=="fdAT")
                throw std::runtime_error("APNG requires sequence decoding");
            pos+=12ull+length;
            if(kind=="IEND"){
                if(length||pos!=input.size())throw std::runtime_error("Invalid PNG IEND");
                break;
            }
        }
    }
    const bool is_jpeg=input.size()>=3&&input[0]==std::byte{0xff}&&input[1]==std::byte{0xd8}&&input[2]==std::byte{0xff};
    const bool is_gif=input.size()>=6&&input[0]==std::byte{'G'}&&input[1]==std::byte{'I'}&&
        input[2]==std::byte{'F'}&&input[3]==std::byte{'8'}&&
        (input[4]==std::byte{'7'}||input[4]==std::byte{'9'})&&input[5]==std::byte{'a'};
    const bool is_tiff=input.size()>=4&&
        ((input[0]==std::byte{'I'}&&input[1]==std::byte{'I'}&&input[2]==std::byte{42}&&input[3]==std::byte{0})||
         (input[0]==std::byte{'M'}&&input[1]==std::byte{'M'}&&input[2]==std::byte{0}&&input[3]==std::byte{42}));
    const bool is_webp=input.size()>=12&&
        std::equal(input.begin(),input.begin()+4,std::array{std::byte{'R'},std::byte{'I'},std::byte{'F'},std::byte{'F'}}.begin())&&
        std::equal(input.begin()+8,input.begin()+12,std::array{std::byte{'W'},std::byte{'E'},std::byte{'B'},std::byte{'P'}}.begin());
    if(!is_png&&!is_jpeg&&!is_gif&&!is_tiff&&!is_webp)throw std::invalid_argument("Unsupported image format");
    if(color_managed&&!is_png&&!is_jpeg&&!is_tiff)
        throw std::runtime_error("Color-managed mode requires PNG, JPEG or TIFF");
    if(is_webp){
        WebPBitstreamFeatures features{};
        const auto* encoded=reinterpret_cast<const std::uint8_t*>(input.data());
        if(WebPGetFeatures(encoded,input.size(),&features)!=VP8_STATUS_OK||features.has_animation)
            throw std::invalid_argument("Invalid or animated WebP image");
        if(features.width<=0||features.height<=0||features.width>8192||features.height>8192)
            throw std::runtime_error("WebP dimensions exceed policy");
        const auto bytes=static_cast<std::uint64_t>(features.width)*features.height*3;
        if(bytes>output.size()||bytes>media::bmp_ipc_limit)
            throw std::runtime_error("WebP output exceeds policy");
        if(!WebPDecodeRGBInto(encoded,input.size(),reinterpret_cast<std::uint8_t*>(output.data()),
            static_cast<std::size_t>(bytes),features.width*3))
            throw std::runtime_error("WebP pixel decode failed");
        return {static_cast<unsigned>(features.width),static_cast<unsigned>(features.height),static_cast<std::size_t>(bytes)};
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
    // Explicit Microsoft codec classes. No extension-based auto discovery,
    // filename input, external codec registration or URL access.
    const CLSID& clsid=is_png?CLSID_WICPngDecoder:is_jpeg?CLSID_WICJpegDecoder:
        is_gif?CLSID_WICGifDecoder:CLSID_WICTiffDecoder;
    check(CoCreateInstance(clsid,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(decoder.GetAddressOf())),
        "Create built-in image codec");
    check(decoder->Initialize(stream.Get(),WICDecodeMetadataCacheOnDemand),"Initialize image codec");
    UINT count{};
    check(decoder->GetFrameCount(&count),"Read frame count");
    if(count!=1)throw std::runtime_error("Only single-frame images supported");
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0,frame.GetAddressOf()),"Open image frame");
    UINT w{},h{};
    check(frame->GetSize(&w,&h),"Read image dimensions");
    const auto bytes=static_cast<std::uint64_t>(w)*h*3;
    if(!w||!h||w>8192||h>8192||bytes>output.size()||bytes>media::bmp_ipc_limit)
        throw std::runtime_error("Image dimensions or output exceed policy");
    if(color_managed)return media_worker::managed::convert(factory.Get(),frame.Get(),w,h,is_jpeg,is_tiff,output);
    ComPtr<IWICFormatConverter> converter;
    check(factory->CreateFormatConverter(converter.GetAddressOf()),"Create RGB converter");
    check(converter->Initialize(frame.Get(),GUID_WICPixelFormat24bppRGB,WICBitmapDitherTypeNone,
        nullptr,0,WICBitmapPaletteTypeCustom),"Convert image to RGB");
    check(converter->CopyPixels(nullptr,w*3,static_cast<UINT>(bytes),reinterpret_cast<BYTE*>(output.data())),
        "Decode image pixels");
    return {w,h,static_cast<std::size_t>(bytes)};
}
