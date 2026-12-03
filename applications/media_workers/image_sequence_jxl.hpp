#pragma once
#include "image_processing/image_sequence_ipc.hpp"
#include "sequence_color.hpp"
#include <jxl/decode.h>
#include <memory>
#include <numeric>

namespace media_worker {
// This backend exposes an integer RGBA16 analysis projection, not raw
// floating-point HDR or ICC preservation. The SDK must be explicitly supplied.
template<class Sink>
media::sequence::Summary decode_jxl_sequence(std::span<const std::byte> source,Sink&& sink,
    media::sequence::Limits limits={},bool managed=false){
    using namespace media::sequence;
    if(source.size()<2||source.size()>limits.max_input_bytes)
        throw std::runtime_error("JPEG XL input exceeds policy");
    if(JxlDecoderVersion()!=13000u)
        throw std::runtime_error("Unqualified JPEG XL SDK version");
    const auto* bytes=reinterpret_cast<const std::uint8_t*>(source.data());
    const auto signature=JxlSignatureCheck(bytes,source.size());
    if(signature!=JXL_SIG_CODESTREAM&&signature!=JXL_SIG_CONTAINER)
        throw std::runtime_error("Invalid JPEG XL signature");
    std::unique_ptr<JxlDecoder,decltype(&JxlDecoderDestroy)> decoder(
        JxlDecoderCreate(nullptr),&JxlDecoderDestroy);
    const auto check=[](JxlDecoderStatus status){
        if(status!=JXL_DEC_SUCCESS)throw std::runtime_error("JPEG XL decoder configuration failed");
    };
    if(!decoder)throw std::runtime_error("Cannot allocate JPEG XL decoder");
    check(JxlDecoderSetCoalescing(decoder.get(),JXL_TRUE));
    check(JxlDecoderSetUnpremultiplyAlpha(decoder.get(),JXL_TRUE));
    check(JxlDecoderSetKeepOrientation(decoder.get(),JXL_FALSE));
    check(JxlDecoderSubscribeEvents(decoder.get(),
        JXL_DEC_BASIC_INFO|JXL_DEC_COLOR_ENCODING|JXL_DEC_FRAME|JXL_DEC_FULL_IMAGE));
    check(JxlDecoderSetInput(decoder.get(),bytes,source.size()));
    JxlDecoderCloseInput(decoder.get());
    JxlBasicInfo info{};
    JxlFrameHeader header{};
    const JxlPixelFormat format{4,JXL_TYPE_UINT16,JXL_NATIVE_ENDIAN,0};
    std::vector<Pixel> rgba;
    std::vector<std::byte> profile;
    std::uint32_t count=0;
    std::uint64_t work=0;
    bool known=false,pending=false,buffer=false,last=false;
    std::size_t n=0;
    static_assert(sizeof(Pixel)==8);
    const auto duration=[&]{
        auto ticks=static_cast<std::uint64_t>(header.duration);
        auto factor=static_cast<std::uint64_t>(info.animation.tps_denominator);
        auto den=static_cast<std::uint64_t>(info.animation.tps_numerator);
        const auto first=std::gcd(ticks,den);ticks/=first;den/=first;
        const auto second=std::gcd(factor,den);factor/=second;den/=second;
        if(ticks*factor>std::numeric_limits<std::uint32_t>::max())
            throw std::runtime_error("JPEG XL exact frame time exceeds wire range");
        return Duration{static_cast<std::uint32_t>(ticks*factor),static_cast<std::uint32_t>(den)};
    };
    for(std::uint64_t events=0;events<static_cast<std::uint64_t>(limits.max_frames)*4+16;++events){
        const auto status=JxlDecoderProcessInput(decoder.get());
        switch(status){
            case JXL_DEC_BASIC_INFO:
                if(known)throw std::runtime_error("Duplicate JPEG XL basic info");
                check(JxlDecoderGetBasicInfo(decoder.get(),&info));
                if(!info.have_animation||!info.animation.tps_numerator||!info.animation.tps_denominator||
                    !info.bits_per_sample||info.bits_per_sample>16||info.exponent_bits_per_sample||
                    info.alpha_bits>16||info.alpha_exponent_bits||
                    info.num_extra_channels>(info.alpha_bits?1u:0u))
                    throw std::runtime_error("Unsupported JPEG XL animation sample format");
                n=pixels(info.xsize,info.ysize,limits);
                known=true;
                break;
            case JXL_DEC_COLOR_ENCODING:
                if(managed){
                    std::size_t size{};
                    check(JxlDecoderGetICCProfileSize(decoder.get(),JXL_COLOR_PROFILE_TARGET_DATA,&size));
                    if(size<132||size>4u*1024u*1024u)throw std::runtime_error("JPEG XL sequence ICC extent");
                    profile.resize(size);
                    check(JxlDecoderGetColorAsICCProfile(decoder.get(),JXL_COLOR_PROFILE_TARGET_DATA,reinterpret_cast<std::uint8_t*>(profile.data()),size));
                }
                break;
            case JXL_DEC_FRAME:
                if(!known||pending||last||count>=limits.max_frames||
                    work>limits.max_total_pixels||n>limits.max_total_pixels-work)
                    throw std::runtime_error("JPEG XL frame exceeds policy");
                check(JxlDecoderGetFrameHeader(decoder.get(),&header));
                pending=true;buffer=false;
                break;
            case JXL_DEC_NEED_IMAGE_OUT_BUFFER:{
                if(!pending||buffer)throw std::runtime_error("Unexpected JPEG XL output request");
                std::size_t extent=0;
                check(JxlDecoderImageOutBufferSize(decoder.get(),&format,&extent));
                if(extent!=n*sizeof(Pixel))throw std::runtime_error("JPEG XL output extent mismatch");
                rgba.resize(n);
                check(JxlDecoderSetImageOutBuffer(decoder.get(),&format,rgba.data(),extent));
                buffer=true;break;
            }
            case JXL_DEC_FULL_IMAGE:{
                if(!pending||!buffer)throw std::runtime_error("Incomplete JPEG XL frame");
                const Frame frame{{0,0,info.xsize,info.ysize},duration(),Blend::source,Disposal::keep,{}};
                if(managed){
                    if(profile.empty())throw std::runtime_error("Missing JPEG XL sequence color profile");
                    const auto converted=sequence_color::icc(rgba,profile);
                    sink(count,info.xsize,info.ysize,frame,std::span<const Pixel>(converted),FrameColor::icc_srgb);
                }else sink(count,info.xsize,info.ysize,frame,std::span<const Pixel>(rgba),FrameColor::native);
                ++count;work+=n;last=header.is_last!=0;pending=false;buffer=false;
                break;
            }
            case JXL_DEC_SUCCESS:
                if(!known||!count||pending||!last)
                    throw std::runtime_error("JPEG XL sequence ended without complete frames");
                return {Kind::animation,Codec::jxl,count,info.xsize,info.ysize,
                    Repeat::total_plays,info.animation.num_loops,0,0};
            default:throw std::runtime_error("JPEG XL sequence decode failed or truncated");
        }
    }
    throw std::runtime_error("JPEG XL event budget exceeded");
}
} // namespace media_worker
