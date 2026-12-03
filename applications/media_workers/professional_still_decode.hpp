#pragma once
#include "image_processing/bmp_decode.hpp"
#include "image_processing/high_precision_color.hpp"
#include "color_management/lcms_transform.hpp"
#include "image_sequence_heif.hpp"
#include <jxl/decode.h>
#include <memory>
#include <functional>

namespace media_worker::professional_still {
using media::color::RGB;
using media::sequence::Pixel;
using NativeBand=std::function<void(unsigned,unsigned,unsigned,std::span<const Pixel>)>;
using FloatBand=std::function<void(unsigned,unsigned,unsigned,std::span<const float>)>;
using ManagedBand=std::function<void(unsigned,unsigned,unsigned,std::span<const double>,unsigned)>;
inline constexpr std::uint64_t pixel_limit=media::rgb_analysis_pixels;
inline std::size_t geometry(unsigned w,unsigned h){
    const auto count=static_cast<std::uint64_t>(w)*h;
    if(!media::valid_analysis_geometry(w,h))
        throw std::runtime_error("Professional still geometry exceeds policy");
    return static_cast<std::size_t>(count);
}
inline std::byte quantize(double v){
    if(!std::isfinite(v))throw std::runtime_error("Nonfinite still projection");
    return static_cast<std::byte>(static_cast<unsigned>(std::lround(std::clamp(v,0.,1.)*255)));
}
inline std::byte encode_linear(double v){
    v=std::clamp(v,0.,1.);
    return quantize(v<=.0031308?12.92*v:1.055*std::pow(v,1./2.4)-.055);
}
inline void write_linear(std::span<std::byte> output,std::size_t index,RGB linear,double alpha){
    for(unsigned c=0;c<3;++c)
        output[index*3+c]=encode_linear(std::clamp(linear[c],0.,1.)*alpha+1.-alpha);
}
inline void project_icc(std::span<const Pixel> rgba,std::span<const std::byte> profile,
    std::span<std::byte> output,std::span<double> precise={}){
    if(!precise.empty()&&precise.size()!=rgba.size()*4)throw std::invalid_argument("ICC RGBA extent");
    const auto info=media::color::validate_icc(profile);
    const bool gray=media::color::signature_is(info.color_space,"GRAY");
    if(!gray&&!media::color::signature_is(info.color_space,"RGB "))
        throw std::runtime_error("Still ICC projection requires RGB or gray");
    const auto model=gray?media::color::Model::gray:media::color::Model::rgb;
    media::color::LcmsTransform transform(profile,model);
    const unsigned channels=gray?1u:3u;
    std::vector<std::uint16_t> input(4096u*channels);
    std::vector<double> mapped(4096u*3);
    for(std::size_t at=0;at<rgba.size();){
        const auto n=std::min<std::size_t>(4096,rgba.size()-at);
        for(std::size_t i=0;i<n;++i){
            const auto& p=rgba[at+i];
            input[i*channels]=p.r;
            if(!gray){input[i*channels+1]=p.g;input[i*channels+2]=p.b;}
            else if(p.r!=p.g||p.r!=p.b)throw std::runtime_error("Gray ICC source channels differ");
        }
        transform.convert(std::span<const std::uint16_t>(input).first(n*channels),std::span(mapped).first(n*3));
        for(std::size_t i=0;i<n;++i){
            RGB linear{};
            for(unsigned c=0;c<3;++c)linear[c]=media::color::srgb_linear(std::clamp(mapped[i*3+c],0.,1.));
            const auto alpha=rgba[at+i].a/65535.;
            if(!precise.empty()){
                for(unsigned c=0;c<3;++c)precise[(at+i)*4+c]=std::clamp(mapped[i*3+c],0.,1.);
                precise[(at+i)*4+3]=alpha;
            }
            if(!output.empty())write_linear(output,at+i,linear,alpha);
        }
        at+=n;
    }
}
inline void project_float_icc(std::span<const float> rgba,std::span<const std::byte> profile,
    std::span<double> precise){
    const auto info=media::color::validate_icc(profile);
    const bool gray=media::color::signature_is(info.color_space,"GRAY");
    if(!gray&&!media::color::signature_is(info.color_space,"RGB "))
        throw std::runtime_error("Float ICC requires RGB or gray");
    if(rgba.empty()||rgba.size()%4||precise.size()!=rgba.size())
        throw std::invalid_argument("Float ICC raster extent");
    const unsigned channels=gray?1u:3u;
    media::color::LcmsTransform transform(profile,gray?media::color::Model::gray:media::color::Model::rgb,
        INTENT_RELATIVE_COLORIMETRIC,true);
    std::vector<float> input(4096u*channels);
    std::vector<double> mapped(4096u*3);
    for(std::size_t at=0;at<rgba.size()/4;){
        const auto n=std::min<std::size_t>(4096,rgba.size()/4-at);
        for(std::size_t i=0;i<n;++i){
            const auto p=(at+i)*4;
            if(gray&&(rgba[p]!=rgba[p+1]||rgba[p]!=rgba[p+2]))throw std::runtime_error("Float gray ICC channels differ");
            for(unsigned c=0;c<channels;++c)input[i*channels+c]=rgba[p+c];
        }
        transform.convert_float(std::span<const float>(input).first(n*channels),std::span(mapped).first(n*3));
        for(std::size_t i=0;i<n;++i){
            for(unsigned c=0;c<3;++c)precise[(at+i)*4+c]=std::clamp(mapped[i*3+c],0.,1.);
            const auto alpha=rgba[(at+i)*4+3];media::color::unit(alpha);
            precise[(at+i)*4+3]=alpha;
        }
        at+=n;
    }
}
inline void project_unmanaged(std::span<const Pixel> rgba,std::span<std::byte> output){
    for(std::size_t i=0;i<rgba.size();++i){
        output[i*3]=quantize(rgba[i].r/65535.);
        output[i*3+1]=quantize(rgba[i].g/65535.);
        output[i*3+2]=quantize(rgba[i].b/65535.);
    }
}
// Explicit SDR review transform; preserve luminance ratios before the final
// gamut clamp. This is not native HDR export or a calibrated display transform.
inline void project_nclx(std::span<const Pixel> rgba,media::color::Nclx spec,std::span<std::byte> output,std::span<double> precise={}){
    for(std::size_t i=0;i<rgba.size();++i){
        const auto& p=rgba[i];
        // libheif already performed YCbCr range/matrix conversion to RGB.
        const RGB signal{p.r/65535.,p.g/65535.,p.b/65535.};
        if(!precise.empty()){
            const auto review=media::color::nclx_review_rgb(signal,spec);
            std::copy(review.begin(),review.end(),precise.begin()+static_cast<std::ptrdiff_t>(i*4));
            precise[i*4+3]=p.a/65535.;
        }
        if(output.empty())continue;
        auto nits=media::color::display_linear_nits(signal,spec);
        if(spec.transfer==16||spec.transfer==18)
            nits=media::color::tone_map(nits,spec.primaries,spec.transfer==16?10000.:1000.,100.,60.);
        auto linear=media::color::convert_to_bt709(nits,spec.primaries);
        for(auto& c:linear)c/=100.;
        write_linear(output,i,linear,p.a/65535.);
    }
}
inline bool is_heif(std::span<const std::byte> input){
    if(input.size()<16||std::string_view(reinterpret_cast<const char*>(input.data()+4),4)!="ftyp")
        return false;
    std::uint32_t size=0;
    for(unsigned i=0;i<4;++i)size=(size<<8)|std::to_integer<std::uint32_t>(input[i]);
    if(size<16||size>input.size()||size%4)return false;
    for(std::size_t at=8;at<size;at+=4){
        if(at==12)continue;
        const std::string_view brand(reinterpret_cast<const char*>(input.data()+at),4);
        if(brand=="heic"||brand=="heix"||brand=="hevc"||brand=="hevx"||brand=="mif1"||
            brand=="msf1"||brand=="avif"||brand=="avis"||brand=="miaf")return true;
    }
    return false;
}
inline bool is_jxl(std::span<const std::byte> input){
    const auto signature=JxlSignatureCheck(reinterpret_cast<const std::uint8_t*>(input.data()),input.size());
    return signature==JXL_SIG_CODESTREAM||signature==JXL_SIG_CONTAINER;
}
template<class Prepare>
media::DecodedDimensions heif_impl(std::span<const std::byte> input,Prepare&& prepare,bool managed,const NativeBand& native={},const ManagedBand& managed_band={}){
    using heif_sequence_detail::check;
    std::unique_ptr<heif_context,decltype(&heif_context_free)> context(heif_context_alloc(),&heif_context_free);
    if(!context||std::string_view(heif_get_version())!="1.23.7")
        throw std::runtime_error("Unqualified HEIF decoder");
    auto* security=heif_context_get_security_limits(context.get());
    if(!security)throw std::runtime_error("HEIF security policy unavailable");
    security->max_image_size_pixels=pixel_limit;security->max_sequence_frames=1;
    heif_context_set_max_decoding_threads(context.get(),0);
    check(heif_context_read_from_memory_without_copy(context.get(),input.data(),input.size(),nullptr));
    if(heif_context_has_sequence(context.get())||heif_context_get_number_of_top_level_images(context.get())!=1)
        throw std::runtime_error("HEIF sequence or image collection requires a separate path");
    heif_image_handle* raw_handle=nullptr;
    check(heif_context_get_primary_image_handle(context.get(),&raw_handle));
    std::unique_ptr<heif_image_handle,decltype(&heif_image_handle_release)> handle(raw_handle,&heif_image_handle_release);
    if(!handle)throw std::runtime_error("Missing HEIF image");
    const auto header_w=heif_image_handle_get_width(handle.get()),header_h=heif_image_handle_get_height(handle.get());
    if(header_w<=0||header_h<=0)throw std::runtime_error("Invalid HEIF header geometry");
    static_cast<void>(geometry(static_cast<unsigned>(header_w),static_cast<unsigned>(header_h)));
    std::unique_ptr<heif_decoding_options,decltype(&heif_decoding_options_free)> options(
        heif_decoding_options_alloc(),&heif_decoding_options_free);
    if(!options)throw std::runtime_error("HEIF options unavailable");
    options->strict_decoding=1;options->convert_hdr_to_8bit=0;
    heif_image* raw_image=nullptr;
    check(heif_decode_image(handle.get(),&raw_image,heif_colorspace_RGB,heif_chroma_444,options.get()));
    std::unique_ptr<heif_image,decltype(&heif_image_release)> image(raw_image,&heif_image_release);
    if(!image||heif_image_get_colorspace(image.get())!=heif_colorspace_RGB||
        heif_image_get_chroma_format(image.get())!=heif_chroma_444)
        throw std::runtime_error("Invalid HEIF decoded RGB layout");
    const int width=heif_image_get_width(image.get(),heif_channel_R),
        height=heif_image_get_height(image.get(),heif_channel_R);
    if(width<=0||height<=0)throw std::runtime_error("Invalid HEIF dimensions");
    const auto w=static_cast<unsigned>(width),h=static_cast<unsigned>(height);
    const auto count=geometry(w,h);
    if(native&&managed)throw std::invalid_argument("Native and managed HEIF output are separate domains");
    std::span<std::byte> output;
    if(!native&&!managed_band){output=prepare(w,h);if(output.size()!=count*3)throw std::runtime_error("HEIF output geometry");}
    const auto r=heif_sequence_detail::plane(image.get(),heif_channel_R,w,h),
        g=heif_sequence_detail::plane(image.get(),heif_channel_G,w,h),
        b=heif_sequence_detail::plane(image.get(),heif_channel_B,w,h);
    const bool alpha=heif_image_has_channel(image.get(),heif_channel_Alpha)!=0;
    if(heif_image_handle_has_alpha_channel(handle.get())&&!alpha)throw std::runtime_error("Missing HEIF alpha");
    const auto a=alpha?heif_sequence_detail::plane(image.get(),heif_channel_Alpha,w,h):heif_sequence_detail::Plane{};
    const bool associated=alpha&&heif_image_is_premultiplied_alpha(image.get())!=0;
    std::vector<std::byte> icc;
    media::color::Nclx nclx{};
    if(managed){
        const auto profile_size=heif_image_get_raw_color_profile_size(image.get());
        heif_color_profile_nclx* raw_profile=nullptr;
        const auto status=heif_image_get_nclx_color_profile(image.get(),&raw_profile);
        std::unique_ptr<heif_color_profile_nclx,decltype(&heif_nclx_color_profile_free)> profile(
            raw_profile,&heif_nclx_color_profile_free);
        if(status.code==heif_error_Ok){
            if(!profile)throw std::runtime_error("Missing HEIF NCLX profile");
            nclx={static_cast<std::uint16_t>(profile->color_primaries),
                static_cast<std::uint16_t>(profile->transfer_characteristics),
                static_cast<std::uint16_t>(profile->matrix_coefficients),profile->full_range_flag!=0};
        }else if(status.code!=heif_error_Color_profile_does_not_exist)check(status);
        // HDR transfer metadata must not be silently replaced by an SDR ICC path.
        if(nclx.transfer!=16&&nclx.transfer!=18&&profile_size){
            if(profile_size>4u*1024u*1024u)throw std::runtime_error("HEIF ICC profile exceeds policy");
            icc.resize(profile_size);
            check(heif_image_get_raw_color_profile(image.get(),icc.data()));
        }else if(!profile)throw std::runtime_error("No supported HEIF source color profile");
    }
    // No second full-resolution RGBA16 image for HEIF. Retain only a band
    // of normalized samples while the isolated codec owns its decoded planes.
    const auto rows=std::min(h,std::max(1u,262144u/w));
    std::vector<Pixel> rgba(static_cast<std::size_t>(rows)*w);
    for(unsigned y=0;y<h;){
        const auto take=std::min(rows,h-y);
        const auto n=static_cast<std::size_t>(take)*w;
        for(unsigned j=0;j<take;++j)for(unsigned x=0;x<w;++x){
            Pixel p{r.at(x,y+j),g.at(x,y+j),b.at(x,y+j),alpha?a.at(x,y+j):static_cast<std::uint16_t>(65535)};
            if(associated){
                p.r=heif_sequence_detail::unassociate(p.r,p.a);
                p.g=heif_sequence_detail::unassociate(p.g,p.a);
                p.b=heif_sequence_detail::unassociate(p.b,p.a);
            }
            rgba[static_cast<std::size_t>(j)*w+x]=p;
        }
        const auto band=std::span<const Pixel>(rgba).first(n);
        if(managed_band){
            std::vector<double> precise(n*4);
            if(!icc.empty())project_icc(band,icc,{},precise);
            else project_nclx(band,nclx,{},precise);
            managed_band(w,h,y,precise,!icc.empty()?1u:nclx.transfer==16?3u:nclx.transfer==18?4u:2u);
        }else if(native)native(w,h,y,band);
        else{
            const auto dst=output.subspan(static_cast<std::size_t>(y)*w*3,n*3);
            if(!managed)project_unmanaged(band,dst);
            else if(!icc.empty())project_icc(band,icc,dst);
            else project_nclx(band,nclx,dst);
        }
        y+=take;
    }
    return {w,h,count*3};
}
template<class Prepare>
media::DecodedDimensions jxl_impl(std::span<const std::byte> input,Prepare&& prepare,bool managed,const NativeBand& native={},const FloatBand& floating={},const ManagedBand& managed_band={}){
    if(native&&managed&&!managed_band)throw std::invalid_argument("Native and managed JPEG XL output are separate domains");
    std::span<std::byte> output;
    if(JxlDecoderVersion()!=13000u)throw std::runtime_error("Unqualified JPEG XL SDK");
    std::unique_ptr<JxlDecoder,decltype(&JxlDecoderDestroy)> decoder(JxlDecoderCreate(nullptr),&JxlDecoderDestroy);
    if(!decoder)throw std::runtime_error("Cannot allocate JPEG XL decoder");
    const auto check=[](JxlDecoderStatus s){if(s!=JXL_DEC_SUCCESS)throw std::runtime_error("JPEG XL decoder configuration");};
    check(JxlDecoderSetKeepOrientation(decoder.get(),JXL_FALSE));
    check(JxlDecoderSetCoalescing(decoder.get(),JXL_TRUE));
    check(JxlDecoderSetUnpremultiplyAlpha(decoder.get(),JXL_TRUE));
    check(JxlDecoderSubscribeEvents(decoder.get(),JXL_DEC_BASIC_INFO|JXL_DEC_COLOR_ENCODING|JXL_DEC_FRAME|JXL_DEC_FULL_IMAGE));
    check(JxlDecoderSetInput(decoder.get(),reinterpret_cast<const std::uint8_t*>(input.data()),input.size()));
    JxlDecoderCloseInput(decoder.get());
    JxlBasicInfo info{};
    JxlFrameHeader frame{};
    JxlPixelFormat format{4,JXL_TYPE_UINT16,JXL_NATIVE_ENDIAN,0};
    static_assert(sizeof(Pixel)==8);
    std::vector<Pixel> rgba;
    std::vector<float> rgba_float;
    bool float_output=false;
    std::vector<std::byte> profile;
    bool basic=false,color=false,pending=false,buffer=false,complete=false;
    std::size_t count=0;
    for(unsigned events=0;events<32;++events){
        switch(JxlDecoderProcessInput(decoder.get())){
            case JXL_DEC_BASIC_INFO:
                if(basic)throw std::runtime_error("Duplicate JPEG XL header");
                check(JxlDecoderGetBasicInfo(decoder.get(),&info));
                if(info.have_animation||!info.bits_per_sample||info.bits_per_sample>32||
                    info.alpha_bits>32||info.num_extra_channels>(info.alpha_bits?1u:0u))
                    throw std::runtime_error("JPEG XL requires a single RGB/gray image with optional alpha");
                float_output=info.exponent_bits_per_sample||info.alpha_exponent_bits||
                    info.bits_per_sample>16||info.alpha_bits>16;
                if(float_output){
                    if(!floating||(!native&&!managed_band))throw std::runtime_error("JPEG XL high-range samples require native float transport");
                    format.data_type=JXL_TYPE_FLOAT;
                }
                count=geometry(info.xsize,info.ysize);
                if(!native&&!managed_band){output=prepare(info.xsize,info.ysize);
                    if(output.size()!=count*3)throw std::runtime_error("JPEG XL output geometry");}
                basic=true;break;
            case JXL_DEC_COLOR_ENCODING:
                if(!basic||color)throw std::runtime_error("Unexpected JPEG XL color information");
                if(managed){
                    std::size_t size=0;
                    check(JxlDecoderGetICCProfileSize(decoder.get(),JXL_COLOR_PROFILE_TARGET_DATA,&size));
                    if(size<132||size>4u*1024u*1024u)throw std::runtime_error("JPEG XL ICC profile size");
                    profile.resize(size);
                    check(JxlDecoderGetColorAsICCProfile(decoder.get(),JXL_COLOR_PROFILE_TARGET_DATA,
                        reinterpret_cast<std::uint8_t*>(profile.data()),size));
                }
                color=true;break;
            case JXL_DEC_FRAME:
                if(!basic||!color||pending||complete)throw std::runtime_error("Unexpected JPEG XL frame");
                check(JxlDecoderGetFrameHeader(decoder.get(),&frame));
                if(!frame.is_last)throw std::runtime_error("JPEG XL still contains extra displayed frames");
                pending=true;break;
            case JXL_DEC_NEED_IMAGE_OUT_BUFFER:{
                if(!pending||buffer)throw std::runtime_error("Unexpected JPEG XL output buffer");
                std::size_t extent=0;check(JxlDecoderImageOutBufferSize(decoder.get(),&format,&extent));
                if(float_output){
                    if(extent!=count*4*sizeof(float))throw std::runtime_error("JPEG XL float output extent");
                    rgba_float.resize(count*4);
                    check(JxlDecoderSetImageOutBuffer(decoder.get(),&format,rgba_float.data(),extent));
                }else{
                    if(extent!=count*sizeof(Pixel))throw std::runtime_error("JPEG XL output extent");
                    rgba.resize(count);
                    check(JxlDecoderSetImageOutBuffer(decoder.get(),&format,rgba.data(),extent));
                }
                buffer=true;break;
            }
            case JXL_DEC_FULL_IMAGE:
                if(!pending||!buffer||complete)throw std::runtime_error("JPEG XL incomplete still");
                complete=true;pending=false;break;
            case JXL_DEC_SUCCESS:
                if(!complete||pending||!basic||!color)throw std::runtime_error("JPEG XL did not complete");
                if(native||managed_band){
                    const auto rows=std::max(1u,131072u/info.xsize);
                    for(unsigned y=0;y<info.ysize;){
                        const auto n=std::min(rows,info.ysize-y);
                        const auto start=static_cast<std::size_t>(y)*info.xsize;
                        const auto length=static_cast<std::size_t>(n)*info.xsize;
                        if(float_output&&managed_band){
                            std::vector<double> precise(length*4);
                            project_float_icc(std::span<const float>(rgba_float).subspan(start*4,length*4),profile,precise);
                            managed_band(info.xsize,info.ysize,y,precise,1);
                        }else if(float_output)floating(info.xsize,info.ysize,y,std::span<const float>(rgba_float).subspan(start*4,length*4));
                        else if(managed_band){
                            std::vector<double> precise(length*4);
                            project_icc(std::span<const Pixel>(rgba).subspan(start,length),profile,{},precise);
                            managed_band(info.xsize,info.ysize,y,precise,1);
                        }else native(info.xsize,info.ysize,y,std::span<const Pixel>(rgba).subspan(start,length));
                        y+=n;
                    }
                }else if(managed)project_icc(rgba,profile,output);else project_unmanaged(rgba,output);
                return {info.xsize,info.ysize,count*3};
            default:throw std::runtime_error("JPEG XL still decoding failed");
        }
    }
    throw std::runtime_error("JPEG XL still event budget exceeded");
}
inline auto fixed_output(std::span<std::byte> output){
    return [output](unsigned w,unsigned h){
        const auto bytes=geometry(w,h)*3;
        if(bytes>output.size())throw std::runtime_error("Legacy still response extent");
        return output.first(bytes);
    };
}
inline media::DecodedDimensions heif(std::span<const std::byte> in,std::span<std::byte> out,bool managed){
    return heif_impl(in,fixed_output(out),managed);
}
inline media::DecodedDimensions jxl(std::span<const std::byte> in,std::span<std::byte> out,bool managed){
    return jxl_impl(in,fixed_output(out),managed);
}
}
