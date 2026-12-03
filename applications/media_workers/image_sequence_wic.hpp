#pragma once

#include "image_processing/apng_sequence.hpp"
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
    media::sequence::Limits limits={}) {
    if(input.size()<4||!((input[0]==std::byte{'I'}&&input[1]==std::byte{'I'}&&
       input[2]==std::byte{42}&&input[3]==std::byte{0})||
       (input[0]==std::byte{'M'}&&input[1]==std::byte{'M'}&&
        input[2]==std::byte{0}&&input[3]==std::byte{42})))
        throw std::runtime_error("Unsupported TIFF container");
    sequence_detail::MemoryDecoder decoder(input,CLSID_WICTiffDecoder,limits);
    const auto count=decoder.count();
    if(!count||count>limits.max_frames)throw std::runtime_error("TIFF page count exceeds policy");
    media::sequence::PageBudget budget(limits);
    for(UINT i=0;i<count;++i) {
        const auto frame=decoder.page(i);
        UINT w{},h{};
        sequence_detail::check(frame->GetSize(&w,&h),"Read TIFF page dimensions");
        static_cast<void>(budget.accept(w,h));
        const auto pixels=decoder.rgba16(frame.Get(),w,h,limits);
        sink(i,w,h,std::span<const media::sequence::Pixel>(pixels));
    }
    return count;
}
} // namespace media_worker
