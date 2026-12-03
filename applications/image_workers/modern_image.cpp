#include "modern_image.hpp"
#include "color_transform.hpp"
#include <libheif/heif.h>
#include <jxl/decode.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
namespace media_worker {
namespace {
constexpr std::uint64_t pixel_budget=64ull*1024*1024;
constexpr std::uint64_t decoded_budget=512ull*1024*1024;
std::string_view view(std::span<const std::byte> input){
    return {reinterpret_cast<const char*>(input.data()),input.size()};
}
std::uint32_t big32(std::span<const std::byte> input,std::size_t offset){
    if(offset>input.size()||input.size()-offset<4)throw std::invalid_argument("Truncated image box");
    std::uint32_t value{};for(unsigned i=0;i<4;++i)value=(value<<8)|std::to_integer<unsigned>(input[offset+i]);return value;
}
bool heif_brand(std::string_view brand){
    constexpr std::array<std::string_view,16> brands{"heic","heix","hevc","hevx","heim","heis","mif1","msf1","avif","avis","mif2","hevm","hevs","heif","MiHB","MiHA"};
    return std::find(brands.begin(),brands.end(),brand)!=brands.end();
}
void check_still_heif(std::span<const std::byte> input){
    const auto bytes=view(input);
    // Explicitly reject timed image sequences rather than silently selecting
    // an unrelated primary poster. Size-zero and extended boxes are bounded.
    for(std::size_t at=0;at<input.size();){
        if(input.size()-at<8)throw std::invalid_argument("Truncated HEIF box");
        std::uint64_t length=big32(input,at);std::size_t header=8;
        if(length==1){length=(static_cast<std::uint64_t>(big32(input,at+8))<<32)|big32(input,at+12);header=16;}
        else if(length==0)length=input.size()-at;
        if(length<header||length>input.size()-at)throw std::invalid_argument("Invalid HEIF box extent");
        const auto type=bytes.substr(at+4,4);
        if(type=="moov")throw std::runtime_error("HEIF timed sequence requires frame-aware analysis");
        if(type=="ftyp"){
            if(length<header+8||(length-header-8)%4!=0)throw std::invalid_argument("Invalid HEIF brands");
            const auto sequence=[](std::string_view b){return b=="avis"||b=="msf1"||b=="hevc"||b=="hevx"||b=="hevm"||b=="hevs";};
            if(sequence(bytes.substr(at+header,4)))throw std::runtime_error("HEIF timed sequence requires frame-aware analysis");
            for(std::size_t p=at+header+8;p<at+static_cast<std::size_t>(length);p+=4)
                if(sequence(bytes.substr(p,4)))throw std::runtime_error("HEIF timed sequence requires frame-aware analysis");
        }
        at+=static_cast<std::size_t>(length);
    }
}
struct Surface{
    unsigned width{},height{},channels{},bits{},index{},frames{};
    bool floating{};
    std::vector<std::byte> bytes;
    std::vector<std::byte> profile{};
    unsigned sample_bytes()const{return floating?4u:bits<=8?1u:2u;}
    std::size_t extent()const{
        const auto pixels=static_cast<std::uint64_t>(width)*height;
        const auto size=pixels*channels*sample_bytes();
        if(!pixels||pixels>pixel_budget||width>65536||height>65536||!channels||channels>4||
           !bits||bits>32||(!floating&&bits>16)||size>decoded_budget)
            throw std::runtime_error("Modern image exceeds decoded geometry budget");
        return static_cast<std::size_t>(size);
    }
    double code(std::size_t p,unsigned c)const{
        const auto* address=bytes.data()+(p*channels+c)*sample_bytes();
        if(floating){float value{};std::memcpy(&value,address,sizeof(value));return value;}
        if(bits<=8)return std::to_integer<unsigned>(*address);
        std::uint16_t value{};std::memcpy(&value,address,sizeof(value));return value;
    }
};
void heif_check(heif_error error,const char* action){
    if(error.code!=heif_error_Ok)throw std::runtime_error(std::string(action)+": "+(error.message?error.message:"HEIF error"));
}
struct ContextClose{void operator()(heif_context* p)const{if(p)heif_context_free(p);}};
struct HandleClose{void operator()(heif_image_handle* p)const{if(p)heif_image_handle_release(p);}};
struct ImageClose{void operator()(heif_image* p)const{if(p)heif_image_release(p);}};
struct OptionsClose{void operator()(heif_decoding_options* p)const{if(p)heif_decoding_options_free(p);}};
Surface heif_decode(std::span<const std::byte> input,unsigned index,bool single,bool color){
    check_still_heif(input);
    std::unique_ptr<heif_context,ContextClose> context(heif_context_alloc());
    if(!context)throw std::bad_alloc();
    auto* limits=heif_context_get_security_limits(context.get());
    if(!limits)throw std::runtime_error("HEIF security limits unavailable");
    limits->max_image_size_pixels=pixel_budget;
    limits->max_number_of_tiles=4096;limits->max_items=4096;
    limits->max_color_profile_size=16u*1024*1024;
    limits->max_memory_block_size=decoded_budget;limits->max_total_memory=768ull*1024*1024;
    limits->max_sequence_frames=1024;
    heif_context_set_max_decoding_threads(context.get(),1);
    heif_check(heif_context_read_from_memory_without_copy(context.get(),input.data(),input.size(),nullptr),"Read HEIF container");
    const auto count=heif_context_get_number_of_top_level_images(context.get());
    if(count<1||count>1024||index>=static_cast<unsigned>(count))throw std::runtime_error("HEIF image index unavailable");
    if(single&&count!=1)throw std::runtime_error("HEIF collection requires explicit item selection");
    std::vector<heif_item_id> ids(static_cast<std::size_t>(count));
    if(heif_context_get_list_of_top_level_image_IDs(context.get(),ids.data(),count)!=count)throw std::runtime_error("Incomplete HEIF item list");
    heif_item_id primary{};heif_check(heif_context_get_primary_image_ID(context.get(),&primary),"Read HEIF primary item");
    const auto found=std::find(ids.begin(),ids.end(),primary);
    if(found==ids.end())throw std::runtime_error("HEIF primary item missing");
    std::iter_swap(ids.begin(),found);
    heif_image_handle* raw_handle{};
    heif_check(heif_context_get_image_handle(context.get(),ids[index],&raw_handle),"Open HEIF image item");
    std::unique_ptr<heif_image_handle,HandleClose> handle(raw_handle);
    const auto w=heif_image_handle_get_width(handle.get()),h=heif_image_handle_get_height(handle.get());
    const auto depth=heif_image_handle_get_luma_bits_per_pixel(handle.get());
    const bool alpha=heif_image_handle_has_alpha_channel(handle.get())!=0;
    if(w<=0||h<=0||depth<1||depth>16)throw std::runtime_error("Invalid HEIF source geometry or bit depth");
    Surface result{static_cast<unsigned>(w),static_cast<unsigned>(h),alpha?4u:3u,
        static_cast<unsigned>(depth),index,static_cast<unsigned>(count),false,{}};
    static_cast<void>(result.extent());
    if(alpha&&heif_image_handle_is_premultiplied_alpha(handle.get()))
        throw std::runtime_error("Associated HEIF alpha requires explicit color-domain conversion");
    const auto chroma=depth<=8?(alpha?heif_chroma_interleaved_RGBA:heif_chroma_interleaved_RGB):
        (alpha?heif_chroma_interleaved_RRGGBBAA_LE:heif_chroma_interleaved_RRGGBB_LE);
    std::unique_ptr<heif_decoding_options,OptionsClose> options(heif_decoding_options_alloc());
    if(!options)throw std::bad_alloc();
    options->strict_decoding=1;options->convert_hdr_to_8bit=0;options->ignore_transformations=0;
    heif_image* raw_image{};
    heif_check(heif_decode_image(handle.get(),&raw_image,heif_colorspace_RGB,chroma,options.get()),"Decode HEIF image");
    std::unique_ptr<heif_image,ImageClose> image(raw_image);
    const auto dw=heif_image_get_width(image.get(),heif_channel_interleaved),dh=heif_image_get_height(image.get(),heif_channel_interleaved);
    const auto bits=heif_image_get_bits_per_pixel_range(image.get(),heif_channel_interleaved);
    if(dw<=0||dh<=0||bits<1||bits>16||bits!=depth)throw std::runtime_error("Unexpected HEIF decoded sample layout");
    result.width=static_cast<unsigned>(dw);result.height=static_cast<unsigned>(dh);
    result.bytes.resize(result.extent());
    size_t stride{};
    const auto* plane=heif_image_get_plane_readonly2(image.get(),heif_channel_interleaved,&stride);
    const auto row=static_cast<std::size_t>(result.width)*result.channels*result.sample_bytes();
    if(!plane||stride<row||stride>decoded_budget||stride*result.height>decoded_budget)
        throw std::runtime_error("Invalid HEIF decoded plane");
    for(unsigned y=0;y<result.height;++y)std::memcpy(result.bytes.data()+y*row,plane+y*stride,row);
    if(color){
        const auto profile_size=heif_image_get_raw_color_profile_size(image.get());
        if(!profile_size||profile_size>16u*1024*1024)throw std::runtime_error("Decoded HEIF ICC profile unavailable");
        result.profile.resize(profile_size);
        heif_check(heif_image_get_raw_color_profile(image.get(),result.profile.data()),"Read decoded HEIF ICC profile");
    }
    if(heif_image_get_decoding_warnings(image.get(),0,nullptr,0)>0)throw std::runtime_error("HEIF decoder reported damaged image");
    return result;
}
struct JxlClose{void operator()(JxlDecoder* p)const{if(p)JxlDecoderDestroy(p);}};
void jxl_check(JxlDecoderStatus status,const char* action){
    if(status!=JXL_DEC_SUCCESS)throw std::runtime_error(action);
}
Surface jxl_decode(std::span<const std::byte> input,unsigned index,bool color){
    if(index)throw std::invalid_argument("JPEG XL still image index unavailable");
    std::unique_ptr<JxlDecoder,JxlClose> decoder(JxlDecoderCreate(nullptr));
    if(!decoder)throw std::bad_alloc();
    auto* dec=decoder.get();
    jxl_check(JxlDecoderSubscribeEvents(dec,JXL_DEC_BASIC_INFO|JXL_DEC_FULL_IMAGE|(color?JXL_DEC_COLOR_ENCODING:0)),"Subscribe JPEG XL decoder");
    jxl_check(JxlDecoderSetUnpremultiplyAlpha(dec,JXL_TRUE),"Configure JPEG XL alpha");
    jxl_check(JxlDecoderSetRenderSpotcolors(dec,JXL_FALSE),"Configure JPEG XL spot colors");
    jxl_check(JxlDecoderSetInput(dec,reinterpret_cast<const std::uint8_t*>(input.data()),input.size()),"Set JPEG XL input");
    JxlDecoderCloseInput(dec);
    Surface result{};JxlPixelFormat format{};bool have_info=false,have_pixels=false;
    for(unsigned step=0;step<64;++step){
        switch(JxlDecoderProcessInput(dec)){
        case JXL_DEC_BASIC_INFO:{
            JxlBasicInfo info{};jxl_check(JxlDecoderGetBasicInfo(dec,&info),"Read JPEG XL basic information");
            if(info.have_animation)throw std::runtime_error("Animated JPEG XL requires frame-aware analysis");
            if((info.num_color_channels!=1&&info.num_color_channels!=3)||info.num_extra_channels>(info.alpha_bits?1u:0u))
                throw std::runtime_error("JPEG XL extra channel layout is not qualified");
            const bool floating=info.exponent_bits_per_sample!=0;
            if(!info.bits_per_sample||(!floating&&info.bits_per_sample>16)||
                (info.alpha_bits&&(info.alpha_bits!=info.bits_per_sample||info.alpha_exponent_bits!=info.exponent_bits_per_sample)))
                throw std::runtime_error("JPEG XL mixed or unsupported sample depth");
            result={info.xsize,info.ysize,info.num_color_channels+(info.alpha_bits?1u:0u),
                floating?32u:info.bits_per_sample,0,1,floating,{}};
            static_cast<void>(result.extent());
            format={result.channels,floating?JXL_TYPE_FLOAT:result.bits<=8?JXL_TYPE_UINT8:JXL_TYPE_UINT16,JXL_NATIVE_ENDIAN,0};
            have_info=true;break;
        }
        case JXL_DEC_COLOR_ENCODING:{
            if(!color||!have_info)throw std::runtime_error("Unexpected JPEG XL color event");
            std::size_t size{};
            jxl_check(JxlDecoderGetICCProfileSize(dec,JXL_COLOR_PROFILE_TARGET_DATA,&size),"Read JPEG XL output ICC size");
            if(!size||size>16u*1024*1024)throw std::runtime_error("JPEG XL ICC exceeds budget");
            result.profile.resize(size);
            jxl_check(JxlDecoderGetColorAsICCProfile(dec,JXL_COLOR_PROFILE_TARGET_DATA,reinterpret_cast<std::uint8_t*>(result.profile.data()),size),"Read JPEG XL output ICC");
            break;
        }
        case JXL_DEC_NEED_IMAGE_OUT_BUFFER:{
            if(!have_info||have_pixels)throw std::runtime_error("Unexpected JPEG XL frame");
            std::size_t size{};
            jxl_check(JxlDecoderImageOutBufferSize(dec,&format,&size),"Read JPEG XL output size");
            if(size!=result.extent())throw std::runtime_error("Invalid JPEG XL output geometry");
            result.bytes.resize(size);
            jxl_check(JxlDecoderSetImageOutBuffer(dec,&format,result.bytes.data(),size),"Set JPEG XL pixel output");
            if(!result.floating){
                const JxlBitDepth bit_depth{JXL_BIT_DEPTH_FROM_CODESTREAM,0,0};
                jxl_check(JxlDecoderSetImageOutBitDepth(dec,&bit_depth),"Preserve JPEG XL integer code depth");
            }
            break;
        }
        case JXL_DEC_FULL_IMAGE:
            if(!have_info||have_pixels||result.bytes.empty())throw std::runtime_error("Unexpected JPEG XL completed frame");
            have_pixels=true;break;
        case JXL_DEC_SUCCESS:
            if(!have_pixels)throw std::runtime_error("Incomplete JPEG XL image");
            return result;
        default:throw std::runtime_error("Invalid or truncated JPEG XL input");
        }
    }
    throw std::runtime_error("JPEG XL decoder exceeded state budget");
}
Surface decode(std::span<const std::byte> input,unsigned index,bool single,bool color=false){
    if(input.empty()||input.size()>media::precision_full_plane_source_limit)throw std::invalid_argument("Modern image source exceeds budget");
    const auto kind=modern_image_kind(input);
    if(kind==ModernImageKind::heif)return heif_decode(input,index,single,color);
    if(kind==ModernImageKind::jxl)return jxl_decode(input,index,color);
    throw std::invalid_argument("Unknown modern image signature");
}
}
ModernImageKind modern_image_kind(std::span<const std::byte> input){
    const auto bytes=view(input);
    if(bytes.starts_with(std::string_view("\xff\x0a",2))||
       bytes.starts_with(std::string_view("\0\0\0\x0cJXL \x0d\x0a\x87\x0a",12)))return ModernImageKind::jxl;
    if(input.size()<16||bytes.substr(4,4)!="ftyp")return ModernImageKind::none;
    const auto length=big32(input,0);
    if(length<16||length>input.size()||length>4096||length%4)return ModernImageKind::none;
    if(heif_brand(bytes.substr(8,4)))return ModernImageKind::heif;
    for(std::size_t at=16;at<length;at+=4)if(heif_brand(bytes.substr(at,4)))return ModernImageKind::heif;
    return ModernImageKind::none;
}
media::PrecisionImage decode_modern_color(std::span<const std::byte> input,unsigned index){
    const auto pixels=decode(input,index,false,true);
    if(pixels.channels<3||pixels.floating)throw std::runtime_error("ICC route requires RGB integer codes");
    LinearColorTransform transform(pixels.profile);
    media::PrecisionImage result{pixels.width,pixels.height,pixels.channels,32,pixels.index,pixels.frames,media::PixelDomain::linear_srgb,0,0,0,{}};
    std::array<media::SampleAccumulator,4> stats;media::LightAccumulator light;
    const auto count=static_cast<std::size_t>(pixels.width)*pixels.height;
    const auto scale=std::ldexp(1.,static_cast<int>(pixels.bits))-1.;
    for(std::size_t p=0;p<count;++p){
        std::array<double,4> values{};
        for(unsigned c=0;c<pixels.channels;++c)values[c]=pixels.code(p,c)/scale;
        transform.apply(values);
        for(unsigned c=0;c<pixels.channels;++c)stats[c].append(values[c]);
        light.append(media::rec709_luminance[0]*values[0]+media::rec709_luminance[1]*values[1]+media::rec709_luminance[2]*values[2]);
    }
    for(unsigned c=0;c<pixels.channels;++c)result.channel[c]=stats[c].finish();
    result.light=light.finish(media::LightBasis::icc_linear_srgb);return result;
}
media::PrecisionImage decode_modern_precision(std::span<const std::byte> input,unsigned index){
    const auto pixels=decode(input,index,false);
    media::PrecisionImage result{pixels.width,pixels.height,pixels.channels,pixels.bits,pixels.index,pixels.frames,
        pixels.floating?media::PixelDomain::decoded_color_float:media::PixelDomain::decoded_color_code,0,0,0,{}};
    std::array<media::SampleAccumulator,4> stats;
    const auto count=static_cast<std::size_t>(pixels.width)*pixels.height;
    for(std::size_t p=0;p<count;++p)for(unsigned c=0;c<pixels.channels;++c)stats[c].append(pixels.code(p,c));
    for(unsigned c=0;c<pixels.channels;++c)result.channel[c]=stats[c].finish();
    media::validate_precision(result);return result;
}
media::DecodedDimensions decode_modern_rgb(std::span<const std::byte> input,std::span<std::byte> output){
    const auto pixels=decode(input,0,true);
    const auto count=static_cast<std::size_t>(pixels.width)*pixels.height;
    if(pixels.width>8192||pixels.height>8192||count*3>output.size()||count*3>media::bmp_ipc_limit)
        throw std::runtime_error("Modern rendered image exceeds RGB8 output budget");
    const auto scale=pixels.floating?1.:std::ldexp(1.,static_cast<int>(pixels.bits))-1.;
    for(std::size_t p=0;p<count;++p)for(unsigned c=0;c<3;++c){
        const auto value=pixels.code(p,pixels.channels<3?0:c);
        if(!std::isfinite(value))throw std::runtime_error("Non-finite modern image sample");
        output[p*3+c]=static_cast<std::byte>(static_cast<unsigned>(std::lround(std::clamp(value/scale,0.,1.)*255.)));
    }
    return {pixels.width,pixels.height,count*3};
}
}
