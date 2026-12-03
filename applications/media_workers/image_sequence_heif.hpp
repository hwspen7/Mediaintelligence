#pragma once
#include "image_processing/image_sequence_ipc.hpp"
#include "sequence_color.hpp"
#include <libheif/heif.h>
#include <libheif/heif_sequences.h>
#include <libheif/heif_security.h>
#include <cstring>
#include <memory>
#include <string_view>

namespace media_worker {
namespace heif_sequence_detail {
inline void check(heif_error error){
    if(error.code!=heif_error_Ok)
        throw std::runtime_error("HEIF sequence operation failed (code "+
            std::to_string(static_cast<int>(error.code))+")");
}
struct Plane {
    const std::uint8_t* data{};
    std::size_t stride{};
    unsigned bytes{},max_value{};
    std::uint16_t at(std::uint32_t x,std::uint32_t y)const{
        const auto* ptr=data+static_cast<std::size_t>(y)*stride+static_cast<std::size_t>(x)*bytes;
        unsigned sample=ptr[0];
        if(bytes==2){
            std::uint16_t native{};
            std::memcpy(&native,ptr,sizeof(native));
            sample=native;
        }
        if(sample>max_value)throw std::runtime_error("HEIF sample exceeds declared precision");
        return static_cast<std::uint16_t>((static_cast<std::uint64_t>(sample)*65535u+max_value/2u)/max_value);
    }
};
inline Plane plane(const heif_image* image,heif_channel channel,std::uint32_t w,std::uint32_t h){
    if(heif_image_get_width(image,channel)!=static_cast<int>(w)||
       heif_image_get_height(image,channel)!=static_cast<int>(h))
        throw std::runtime_error("HEIF plane geometry mismatch");
    const int range=heif_image_get_bits_per_pixel_range(image,channel);
    const int storage=heif_image_get_bits_per_pixel(image,channel);
    if(range<1||range>16||(storage!=8&&storage!=16)||range>storage)
        throw std::runtime_error("Unsupported HEIF integer plane");
    Plane p;
    p.bytes=static_cast<unsigned>(storage)/8;
    p.max_value=(1u<<static_cast<unsigned>(range))-1u;
    p.data=heif_image_get_plane_readonly2(image,channel,&p.stride);
    if(!p.data||p.stride<static_cast<std::size_t>(w)*p.bytes||
       p.stride>std::numeric_limits<std::size_t>::max()/h)
        throw std::runtime_error("Invalid HEIF plane stride");
    return p;
}
inline std::uint16_t unassociate(std::uint16_t value,std::uint16_t alpha){
    if(!alpha)return 0;
    return static_cast<std::uint16_t>(std::min<std::uint64_t>(65535,
        (static_cast<std::uint64_t>(value)*65535u+alpha/2u)/alpha));
}
} // namespace heif_sequence_detail

// Decode the physical visual track once, without expanding its edit-list
// repetitions. Dynamic plugins must be disabled in the separately qualified
// static SDK. RGB is an analysis projection, not native ICC/HDR evidence.
template<class Sink>
media::sequence::Summary decode_heif_sequence(std::span<const std::byte> source,Sink&& sink,
    media::sequence::Limits limits={},bool managed=false){
    using namespace media::sequence;
    using heif_sequence_detail::check;
    if(source.size()<16||source.size()>limits.max_input_bytes)
        throw std::runtime_error("HEIF sequence input exceeds policy");
    if(std::string_view(heif_get_version())!="1.23.7")
        throw std::runtime_error("Unqualified HEIF SDK version");
    std::unique_ptr<heif_context,decltype(&heif_context_free)> context(
        heif_context_alloc(),&heif_context_free);
    if(!context)throw std::runtime_error("Cannot allocate HEIF sequence context");
    auto* security=heif_context_get_security_limits(context.get());
    if(!security)throw std::runtime_error("Missing HEIF security limits");
    security->max_image_size_pixels=limits.max_canvas_pixels;
    security->max_sequence_frames=limits.max_frames;
    heif_context_set_max_decoding_threads(context.get(),0);
    check(heif_context_read_from_memory_without_copy(context.get(),source.data(),source.size(),nullptr));
    if(!heif_context_has_sequence(context.get()))throw std::runtime_error("Not a HEIF sequence");
    const int tracks=heif_context_number_of_sequence_tracks(context.get());
    if(tracks<=0||tracks>64)throw std::runtime_error("HEIF track count exceeds policy");
    std::vector<std::uint32_t> ids(static_cast<std::size_t>(tracks));
    heif_context_get_track_ids(context.get(),ids.data());
    using Track=std::unique_ptr<heif_track,decltype(&heif_track_release)>;
    Track track(nullptr,&heif_track_release);
    for(auto id:ids){
        Track candidate(heif_context_get_track(context.get(),id),&heif_track_release);
        if(!candidate)throw std::runtime_error("Invalid HEIF track");
        const auto type=static_cast<std::uint32_t>(heif_track_get_track_handler_type(candidate.get()));
        constexpr auto pict=0x70696374u,vide=0x76696465u;
        if(type!=pict&&type!=vide)continue;
        const auto* auxiliary=heif_track_get_auxiliary_info_type_urn(candidate.get());
        if(auxiliary&&*auxiliary)continue;
        if(track)throw std::runtime_error("Ambiguous HEIF visual tracks");
        track=std::move(candidate);
    }
    if(!track)throw std::runtime_error("Missing HEIF visual sequence track");
    std::uint16_t width{},height{};
    check(heif_track_get_image_resolution(track.get(),&width,&height));
    const auto n=pixels(width,height,limits);
    const auto timescale=heif_track_get_timescale(track.get());
    const auto repetitions=heif_track_get_number_of_repetitions(track.get());
    if(!timescale||!repetitions)throw std::runtime_error("Unsupported HEIF edit-list timing");
    const bool expect_alpha=heif_track_has_alpha_channel(track.get())!=0;
    std::unique_ptr<heif_decoding_options,decltype(&heif_decoding_options_free)> options(
        heif_decoding_options_alloc(),&heif_decoding_options_free);
    if(!options)throw std::runtime_error("Cannot allocate HEIF sequence options");
    options->ignore_sequence_editlist=1;
    options->strict_decoding=1;
    std::vector<Pixel> rgba(n);
    std::uint32_t count=0;
    std::uint64_t work=0;
    for(;;){
        heif_image* raw=nullptr;
        const auto error=heif_track_decode_next_image(track.get(),&raw,
            heif_colorspace_RGB,heif_chroma_444,options.get());
        std::unique_ptr<heif_image,decltype(&heif_image_release)> image(raw,&heif_image_release);
        if(error.code==heif_error_End_of_sequence){
            if(image||!count)throw std::runtime_error("Invalid HEIF sequence completion");
            break;
        }
        check(error);
        if(!image||count>=limits.max_frames||work>limits.max_total_pixels||n>limits.max_total_pixels-work||
            heif_image_get_colorspace(image.get())!=heif_colorspace_RGB||
            heif_image_get_chroma_format(image.get())!=heif_chroma_444)
            throw std::runtime_error("HEIF frame exceeds policy or unsupported projection");
        const auto r=heif_sequence_detail::plane(image.get(),heif_channel_R,width,height);
        const auto g=heif_sequence_detail::plane(image.get(),heif_channel_G,width,height);
        const auto b=heif_sequence_detail::plane(image.get(),heif_channel_B,width,height);
        const bool alpha=heif_image_has_channel(image.get(),heif_channel_Alpha)!=0;
        if(expect_alpha&&!alpha)throw std::runtime_error("HEIF alpha plane missing");
        const auto a=alpha?heif_sequence_detail::plane(image.get(),heif_channel_Alpha,width,height):
            heif_sequence_detail::Plane{};
        const bool associated=alpha&&heif_image_is_premultiplied_alpha(image.get())!=0;
        for(std::uint32_t y=0;y<height;++y)for(std::uint32_t x=0;x<width;++x){
            Pixel p{r.at(x,y),g.at(x,y),b.at(x,y),
                alpha?a.at(x,y):static_cast<std::uint16_t>(65535)};
            if(associated){
                p.r=heif_sequence_detail::unassociate(p.r,p.a);
                p.g=heif_sequence_detail::unassociate(p.g,p.a);
                p.b=heif_sequence_detail::unassociate(p.b,p.a);
            }
            rgba[static_cast<std::size_t>(y)*width+x]=p;
        }
        const Frame f{{0,0,width,height},{heif_image_get_duration(image.get()),timescale},
            Blend::source,Disposal::keep,{}};
        FrameColor color=FrameColor::native;
        if(managed){
            heif_color_profile_nclx* raw_profile=nullptr;
            const auto status=heif_image_get_nclx_color_profile(image.get(),&raw_profile);
            std::unique_ptr<heif_color_profile_nclx,decltype(&heif_nclx_color_profile_free)> profile(raw_profile,&heif_nclx_color_profile_free);
            if(status.code!=heif_error_Ok&&status.code!=heif_error_Color_profile_does_not_exist)check(status);
            const auto size=heif_image_get_raw_color_profile_size(image.get());
            const bool hdr=profile&&(profile->transfer_characteristics==16||profile->transfer_characteristics==18);
            if(size&&!hdr){
                if(size>4u*1024u*1024u)throw std::runtime_error("HEIF frame ICC extent");
                std::vector<std::byte> icc(size);check(heif_image_get_raw_color_profile(image.get(),icc.data()));
                rgba=sequence_color::icc(rgba,icc);color=FrameColor::icc_srgb;
            }else if(profile){
                const media::color::Nclx spec{static_cast<std::uint16_t>(profile->color_primaries),
                    static_cast<std::uint16_t>(profile->transfer_characteristics),static_cast<std::uint16_t>(profile->matrix_coefficients),profile->full_range_flag!=0};
                sequence_color::nclx(rgba,spec);
                color=spec.transfer==16?FrameColor::nclx_pq:spec.transfer==18?FrameColor::nclx_hlg:FrameColor::nclx_sdr;
            }else throw std::runtime_error("Missing HEIF frame color profile");
        }
        sink(count,width,height,f,std::span<const Pixel>(rgba),color);
        ++count;work+=n;
    }
    return {Kind::animation,Codec::heif,count,width,height,Repeat::total_plays,
        repetitions==0xffffffffu?0u:repetitions,0,0};
}
} // namespace media_worker
