#pragma once

#include "image_processing/apng_sequence.hpp"
#include "image_processing/image_sequence_ipc.hpp"
#include "image_processing/native_tiff.hpp"
#include "color_managed_decode.hpp"
#include "sequence_color.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <string>

namespace media_worker::sequence_detail {
using Microsoft::WRL::ComPtr;
using namespace media::sequence;

inline void check(HRESULT status,const char* message) {
    if(FAILED(status)) throw std::runtime_error(std::string(message)+
        " (HRESULT "+std::to_string(static_cast<unsigned long>(status))+")");
}
struct Com {
    Com(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Initialize sequence COM");}
    ~Com(){CoUninitialize();}
    Com(const Com&)=delete;
    Com& operator=(const Com&)=delete;
};
class MemoryDecoder {
    Com com_;
    std::vector<std::byte> copy_;
    ComPtr<IWICImagingFactory> factory_;
    ComPtr<IWICStream> stream_;
    ComPtr<IWICBitmapDecoder> decoder_;
public:
    MemoryDecoder(std::span<const std::byte> encoded,const CLSID& codec,const Limits& limits) {
        if(encoded.empty()||encoded.size()>limits.max_input_bytes||
            encoded.size()>std::numeric_limits<DWORD>::max())
            throw std::runtime_error("Image sequence source exceeds WIC policy");
        copy_.assign(encoded.begin(),encoded.end());
        check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory_.GetAddressOf())),"Create sequence image factory");
        check(factory_->CreateStream(stream_.GetAddressOf()),"Create sequence image stream");
        check(stream_->InitializeFromMemory(reinterpret_cast<BYTE*>(copy_.data()),
            static_cast<DWORD>(copy_.size())),"Initialize sequence image stream");
        check(CoCreateInstance(codec,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(decoder_.GetAddressOf())),"Create explicit WIC sequence codec");
        check(decoder_->Initialize(stream_.Get(),WICDecodeMetadataCacheOnDemand),"Open WIC sequence");
    }
    IWICImagingFactory* factory() const{return factory_.Get();}
    UINT count() const {
        UINT count{};
        check(decoder_->GetFrameCount(&count),"Read WIC sequence count");
        return count;
    }
    ComPtr<IWICBitmapFrameDecode> page(UINT index) const {
        ComPtr<IWICBitmapFrameDecode> result;
        check(decoder_->GetFrame(index,result.GetAddressOf()),"Open WIC image page");
        return result;
    }
    std::vector<Pixel> rgba16(IWICBitmapFrameDecode* frame,UINT w,UINT h,const Limits& limits) const {
        const auto n=pixels(w,h,limits);
        static_assert(sizeof(Pixel)==8);
        if(n>std::numeric_limits<UINT>::max()/sizeof(Pixel)||
            w>std::numeric_limits<UINT>::max()/sizeof(Pixel))
            throw std::runtime_error("WIC sequence output exceeds policy");
        ComPtr<IWICFormatConverter> converter;
        check(factory_->CreateFormatConverter(converter.GetAddressOf()),"Create sequence format converter");
        WICPixelFormatGUID native{};
        check(frame->GetPixelFormat(&native),"Read sequence pixel format");
        BOOL possible{};
        check(converter->CanConvert(native,GUID_WICPixelFormat64bppRGBA,&possible),"Check RGBA16 conversion");
        if(!possible)throw std::runtime_error("WIC source cannot be projected to RGBA16");
        check(converter->Initialize(frame,GUID_WICPixelFormat64bppRGBA,
            WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom),"Convert sequence frame");
        std::vector<Pixel> result(n);
        check(converter->CopyPixels(nullptr,static_cast<UINT>(w*sizeof(Pixel)),
            static_cast<UINT>(n*sizeof(Pixel)),reinterpret_cast<BYTE*>(result.data())),"Decode sequence frame");
        return result;
    }
};
// Read ICC tag 34675 directly from each classic TIFF IFD. The source is
// caller-owned, bounded and immutable for the lifetime of these views.
inline std::vector<std::span<const std::byte>> tiff_page_profiles(std::span<const std::byte> input,unsigned max_pages){
    if(input.size()<8)throw std::runtime_error("Truncated TIFF profile directory");
    const bool little=input[0]==std::byte{'I'}&&input[1]==std::byte{'I'};
    if(!little&&!(input[0]==std::byte{'M'}&&input[1]==std::byte{'M'}))
        throw std::runtime_error("Invalid TIFF profile byte order");
    const auto get=[&](std::size_t at,unsigned bytes){return media::native_tiff::integer(input,at,bytes,little);};
    if(get(2,2)!=42)throw std::runtime_error("Unsupported TIFF profile directory");
    auto offset=get(4,4);
    std::set<std::uint64_t> visited;
    std::vector<std::span<const std::byte>> profiles;
    while(offset){
        if(offset<8||offset%2||offset>input.size()||input.size()-offset<2||
            profiles.size()>=max_pages||!visited.insert(offset).second)
            throw std::runtime_error("Invalid TIFF ICC directory chain");
        const auto start=static_cast<std::size_t>(offset);
        const auto count=get(start,2);
        if(!count||count>4096||input.size()-start-2<count*12+4)
            throw std::runtime_error("Invalid TIFF ICC directory extent");
        std::span<const std::byte> profile;
        for(std::size_t j=0;j<count;++j){
            const auto at=start+2+j*12;
            if(get(at,2)!=34675)continue;
            const auto bytes=get(at+4,4),data=get(at+8,4);
            if(!profile.empty()||get(at+2,2)!=7||bytes<132||bytes>4u*1024u*1024u||
                data<8||data>input.size()||bytes>input.size()-data)
                throw std::runtime_error("Invalid TIFF ICC tag extent");
            profile=input.subspan(static_cast<std::size_t>(data),static_cast<std::size_t>(bytes));
            static_cast<void>(media::color::validate_icc(profile));
        }
        profiles.push_back(profile);
        offset=get(start+2+static_cast<std::size_t>(count)*12,4);
    }
    if(profiles.empty())throw std::runtime_error("Missing TIFF ICC directory");
    return profiles;
}
inline std::vector<std::byte> png_profile(std::span<const std::byte> source,const Limits& limits){
    MemoryDecoder decoder(source,CLSID_WICPngDecoder,limits);
    const auto frame=decoder.page(0);
    auto context=managed::source_context(decoder.factory(),frame.Get(),true);
    if(!context)return {};
    WICColorContextType kind{};managed::check(context->GetType(&kind),"APNG color context");
    if(kind!=WICColorContextProfile)return {};
    UINT bytes{},got{};
    managed::check(context->GetProfileBytes(0,nullptr,&bytes),"APNG ICC size");
    if(bytes<132||bytes>4u*1024u*1024u)throw std::runtime_error("APNG ICC extent");
    std::vector<std::byte> profile(bytes);
    managed::check(context->GetProfileBytes(bytes,reinterpret_cast<BYTE*>(profile.data()),&got),"APNG ICC");
    if(got!=bytes)throw std::runtime_error("APNG ICC size changed");
    return profile;
}
inline std::vector<Pixel> decode_png_patch(std::span<const std::byte> source,
    std::uint32_t width,std::uint32_t height,const Limits& limits) {
    MemoryDecoder decoder(source,CLSID_WICPngDecoder,limits);
    if(decoder.count()!=1)throw std::runtime_error("Reconstructed APNG patch is not a single PNG");
    const auto frame=decoder.page(0);
    UINT w{},h{};
    check(frame->GetSize(&w,&h),"Read APNG patch dimensions");
    if(w!=width||h!=height)throw std::runtime_error("APNG decoded patch geometry mismatch");
    return decoder.rgba16(frame.Get(),w,h,limits);
}
} // namespace media_worker::sequence_detail

namespace media_worker {

template<class Sink>
media::sequence::ApngInfo decode_apng_wic(std::span<const std::byte> input,Sink&& sink,
    media::sequence::Limits limits={}) {
    return media::sequence::decode_apng(input,[&](auto source,auto w,auto h) {
        return sequence_detail::decode_png_patch(source,w,h,limits);
    },sink,limits);
}

// Independent TIFF pages, not animation frames. RGBA16 is an analysis
// projection, not a promise to preserve original TIFF float, CMYK, ICC or
// arbitrary scientific samples. No filesystem path is passed to WIC.
template<class Sink>
std::uint32_t decode_tiff_pages_wic(std::span<const std::byte> input,Sink&& sink,
    media::sequence::Limits limits={},bool managed_color=false) {
    if(input.size()<4||!((input[0]==std::byte{'I'}&&input[1]==std::byte{'I'}&&
       input[2]==std::byte{42}&&input[3]==std::byte{0})||
       (input[0]==std::byte{'M'}&&input[1]==std::byte{'M'}&&
        input[2]==std::byte{0}&&input[3]==std::byte{42})))
        throw std::runtime_error("Unsupported TIFF container");
    sequence_detail::MemoryDecoder decoder(input,CLSID_WICTiffDecoder,limits);
    const auto count=decoder.count();
    if(!count||count>limits.max_frames)throw std::runtime_error("TIFF page count exceeds policy");
    const auto profiles=managed_color?sequence_detail::tiff_page_profiles(input,limits.max_frames):
        std::vector<std::span<const std::byte>>{};
    if(managed_color&&profiles.size()!=count)throw std::runtime_error("TIFF ICC page count mismatch");
    media::sequence::PageBudget budget(limits);
    for(UINT i=0;i<count;++i) {
        const auto frame=decoder.page(i);
        UINT w{},h{};
        sequence_detail::check(frame->GetSize(&w,&h),"Read TIFF page dimensions");
        static_cast<void>(budget.accept(w,h));
        if(managed_color){
            const auto n=media::sequence::pixels(w,h,limits);
            WICPixelFormatGUID native{};sequence_detail::check(frame->GetPixelFormat(&native),"TIFF page color layout");
            if(native==GUID_WICPixelFormat128bppRGBAFloat||native==GUID_WICPixelFormat128bppRGBFloat||
                native==GUID_WICPixelFormat32bppGrayFloat||native==GUID_WICPixelFormat64bppRGBAHalf)
                throw std::runtime_error("Floating TIFF page requires separate native color projection");
            std::vector<double> rgba(n*4);
            unsigned domain=0;
            const auto d=managed::convert(decoder.factory(),frame.Get(),w,h,false,true,{},rgba,true,&domain,profiles[i]);
            std::vector<media::sequence::Pixel> p(n);
            for(std::size_t k=0;k<n;++k)p[k]={sequence_color::encode(rgba[k*4]),sequence_color::encode(rgba[k*4+1]),
                sequence_color::encode(rgba[k*4+2]),sequence_color::encode(rgba[k*4+3])};
            const auto color=domain==1?media::sequence::FrameColor::icc_srgb:domain==5?media::sequence::FrameColor::exif_srgb:media::sequence::FrameColor::assumed_srgb;
            sink(i,d.width,d.height,std::span<const media::sequence::Pixel>(p),color);
        }else{
            const auto p=decoder.rgba16(frame.Get(),w,h,limits);
            sink(i,w,h,std::span<const media::sequence::Pixel>(p),media::sequence::FrameColor::native);
        }
    }
    return count;
}
} // namespace media_worker
