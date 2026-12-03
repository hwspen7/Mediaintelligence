#include "precision_decode.hpp"
#include "image_processing/image_precision.hpp"
#include "image_processing/raw_signature.hpp"
#include "../media_workers/video_stream.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <cstring>
#include <string>
#include <string_view>
#ifdef MEDIA_EXTENDED_CODECS
#include <libraw/libraw.h>
#include "precision_tiff.hpp"
#include "modern_image.hpp"
#include "precision_exr.hpp"
#include "precision_dng.hpp"
#include "color_transform.hpp"
#include "camera_color.hpp"
#endif
namespace {
using Microsoft::WRL::ComPtr;
void check(HRESULT result,const char* message){
    if(FAILED(result))throw std::runtime_error(std::string(message)+" (HRESULT "+std::to_string(static_cast<unsigned long>(result))+")");
}
struct Mapping{HANDLE value{};~Mapping(){if(value)CloseHandle(value);}};
struct View{void* value{};~View(){if(value)UnmapViewOfFile(value);}};
struct Com{Com(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Initialize image COM");}~Com(){CoUninitialize();}};
#ifdef MEDIA_EXTENDED_CODECS
void raw_check(int result,const char* message){if(result!=LIBRAW_SUCCESS)throw std::runtime_error(std::string(message)+": "+libraw_strerror(result));}
media::PrecisionImage sensor(std::span<const std::byte> bytes,unsigned frame){
    if(bytes.size()>media::precision_full_plane_source_limit)throw std::runtime_error("LibRaw full-plane input exceeds budget");
    LibRaw raw;
    raw.imgdata.rawparams.max_raw_memory_mb=512;
    raw.imgdata.rawparams.use_rawspeed=0;raw.imgdata.rawparams.use_dngsdk=0;
    raw.imgdata.rawparams.shot_select=frame;
    raw.imgdata.rawparams.options &= ~static_cast<unsigned>(LIBRAW_RAWOPTIONS_CONVERTFLOAT_TO_INT);
    raw_check(raw.open_buffer(bytes.data(),bytes.size()),"Open RAW precision source");
    const auto frames=raw.imgdata.idata.raw_count;
    if(!frames||frames>1024||frame>=frames)throw std::invalid_argument("RAW shot unavailable");
    const auto& geometry=raw.imgdata.sizes;
    if(!geometry.raw_width||!geometry.raw_height||
       static_cast<std::uint64_t>(geometry.raw_width)*geometry.raw_height>media::precision_full_plane_pixel_limit)
        throw std::runtime_error("RAW sensor exceeds pixel budget");
    raw_check(raw.unpack(),"Unpack RAW sensor precision");
    if(raw.error_count()!=0)throw std::runtime_error("RAW sensor data contains decoding errors");
    const auto& data=raw.imgdata.rawdata;
    const auto& sizes=data.sizes;
    // Sensor storage geometry, including optical black margins. Do not call
    // dcraw_process: black subtraction, white balance and gamma are not applied.
    const auto w=static_cast<unsigned>(sizes.raw_width),h=static_cast<unsigned>(sizes.raw_height);
    const auto pixels=static_cast<std::uint64_t>(w)*h;
    if(!pixels||pixels>media::precision_full_plane_pixel_limit)throw std::runtime_error("Invalid RAW storage geometry");
    const void* plane=nullptr;unsigned channels=0;bool floating=false;
    if(data.float_image){plane=data.float_image;channels=1;floating=true;}
    else if(data.float3_image){plane=data.float3_image;channels=3;floating=true;}
    else if(data.float4_image){plane=data.float4_image;channels=4;floating=true;}
    else if(data.raw_image){plane=data.raw_image;channels=1;}
    else if(data.color3_image){plane=data.color3_image;channels=3;}
    else if(data.color4_image){plane=data.color4_image;channels=4;}
    if(!plane)throw std::runtime_error("No unpacked RAW sensor plane");
    const auto sample_bytes=floating?4u:2u;
    const auto row=static_cast<std::size_t>(w)*channels*sample_bytes;
    const auto pitch=static_cast<std::size_t>(sizes.raw_pitch);
    if(pitch<row||pitch>row+65536||static_cast<std::uint64_t>(pitch)*h>512ull*1024*1024)
        throw std::runtime_error("Unsupported RAW sensor pitch");
    const auto black=data.color.black,white=data.color.maximum;
    const auto orientation=sizes.flip>=0&&sizes.flip<=8?static_cast<unsigned>(sizes.flip):0u;
    media::PrecisionImage result{w,h,channels,floating?32u:16u,frame,frames,
        floating?media::PixelDomain::raw_float_sensor:media::PixelDomain::raw_unsigned_sensor,black,white,orientation,{}};
    std::array<media::SampleAccumulator,4> stats;
    const auto* source=static_cast<const std::byte*>(plane);
    for(unsigned y=0;y<h;++y){
        const auto* line=source+static_cast<std::size_t>(y)*pitch;
        for(unsigned x=0;x<w;++x)for(unsigned c=0;c<channels;++c){
            const auto* sample=line+(static_cast<std::size_t>(x)*channels+c)*sample_bytes;
            if(floating){float value{};std::memcpy(&value,sample,sizeof(value));stats[c].append(value);}
            else{std::uint16_t value{};std::memcpy(&value,sample,sizeof(value));stats[c].append(value);}
        }
    }
    for(unsigned c=0;c<channels;++c)result.channel[c]=stats[c].finish();
    return result;
}
#endif
struct Format{unsigned channels{},bits{};bool floating{};bool bgr{};unsigned stored_channels{};};
Format pixel_format(const WICPixelFormatGUID& pixel){
    if(pixel==GUID_WICPixelFormat8bppGray)return {1,8,false};
    if(pixel==GUID_WICPixelFormat16bppGray)return {1,16,false};
    if(pixel==GUID_WICPixelFormat24bppRGB)return {3,8,false};
    if(pixel==GUID_WICPixelFormat24bppBGR)return {3,8,false,true};
    if(pixel==GUID_WICPixelFormat32bppBGR)return {3,8,false,true,4};
    if(pixel==GUID_WICPixelFormat32bppBGRA)return {4,8,false,true};
    if(pixel==GUID_WICPixelFormat32bppRGBA)return {4,8,false};
    if(pixel==GUID_WICPixelFormat48bppRGB)return {3,16,false};
    if(pixel==GUID_WICPixelFormat64bppRGBA)return {4,16,false};
    if(pixel==GUID_WICPixelFormat32bppGrayFloat)return {1,32,true};
    if(pixel==GUID_WICPixelFormat96bppRGBFloat)return {3,32,true};
    if(pixel==GUID_WICPixelFormat128bppRGBAFloat)return {4,32,true};
    throw std::runtime_error("Native pixel layout is not qualified for exact sample analysis");
}
media::PrecisionImage wic(std::span<const std::byte> bytes,const std::shared_ptr<media_worker::FileSource>& source,unsigned index,bool color_managed){
#ifndef MEDIA_EXTENDED_CODECS
    if(color_managed)throw std::runtime_error("ICC color management requires the extended build");
#endif
    if(bytes.size()>media::precision_full_plane_source_limit)throw std::runtime_error("WIC source exceeds budget");
    const std::string_view signature(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    const auto has=[&](std::string_view prefix){return signature.starts_with(prefix);};
    const CLSID* codec=nullptr;
    if(has(std::string_view("\x89PNG\r\n\x1a\n",8)))codec=&CLSID_WICPngDecoder;
    else if(has(std::string_view("II\x2a\0",4))||has(std::string_view("MM\0\x2a",4)))codec=&CLSID_WICTiffDecoder;
    else if(has(std::string_view("\xff\xd8\xff",3)))codec=&CLSID_WICJpegDecoder;
    else if(has("BM"))codec=&CLSID_WICBmpDecoder;
    if(!codec)throw std::runtime_error("Exact sample analysis has no qualified decoder for this container");
    if(codec==&CLSID_WICPngDecoder){
        for(std::size_t at=8;at+12<=bytes.size();){
            std::uint32_t n=0;for(unsigned j=0;j<4;++j)n=(n<<8)|std::to_integer<unsigned>(bytes[at+j]);
            if(n>bytes.size()-at-12)throw std::runtime_error("Invalid PNG chunk");
            if(signature.substr(at+4,4)=="acTL")throw std::runtime_error("Animated PNG needs frame compositing");
            if(signature.substr(at+4,4)=="IEND")break;
            at+=static_cast<std::size_t>(n)+12;
        }
    }
    Com com;ComPtr<IStream> stream;stream.Attach(new media_worker::VideoStream(source));
    ComPtr<IWICBitmapDecoder> decoder;
    check(CoCreateInstance(*codec,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(decoder.GetAddressOf())),"Create precise image codec");
    check(decoder->Initialize(stream.Get(),WICDecodeMetadataCacheOnDemand),"Open precise image codec");
    UINT count{};check(decoder->GetFrameCount(&count),"Read precise frame count");
    if(!count||count>1024||index>=count)throw std::invalid_argument("Image frame unavailable");
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(index,frame.GetAddressOf()),"Open precise frame");
    UINT w{},h{};check(frame->GetSize(&w,&h),"Read precise dimensions");
    if(!w||!h||static_cast<std::uint64_t>(w)*h>media::precision_full_plane_pixel_limit||w>65536||h>65536)
        throw std::runtime_error("Precise image exceeds geometry budget");
    WICPixelFormatGUID pixel{};check(frame->GetPixelFormat(&pixel),"Read native pixel layout");
    const auto format=pixel_format(pixel);
    const auto sample_bytes=format.bits/8;
#ifdef MEDIA_EXTENDED_CODECS
    std::unique_ptr<media_worker::LinearColorTransform> transform;
    unsigned orientation=0;
    media::LightAccumulator light;
    if(color_managed){
        if(format.channels<3||format.floating)throw std::runtime_error("ICC color route requires unassociated RGB integer pixels");
        transform=media_worker::make_wic_color_transform(frame.Get());
        orientation=media_worker::wic_orientation(frame.Get());
    }
#endif
    const auto stored=format.stored_channels?format.stored_channels:format.channels;
    const auto stride=w*stored*sample_bytes;
    const auto rows=std::max(1u,std::min(128u,(1024u*1024u)/stride));
    std::vector<std::byte> block(static_cast<std::size_t>(stride)*rows);
    std::array<media::SampleAccumulator,4> stats;
    for(unsigned y=0;y<h;){
        const auto height=std::min(rows,h-y);
        WICRect rect{0,static_cast<INT>(y),static_cast<INT>(w),static_cast<INT>(height)};
        check(frame->CopyPixels(&rect,stride,stride*height,reinterpret_cast<BYTE*>(block.data())),"Read native precision rows");
        for(std::size_t pixel_index=0;pixel_index<static_cast<std::size_t>(w)*height;++pixel_index){
            std::array<double,4> values{};
            for(unsigned c=0;c<format.channels;++c){
            const auto source_channel=format.bgr&&c<3?2u-c:c;
            const auto* sample=block.data()+(pixel_index*stored+source_channel)*sample_bytes;
            if(format.floating){float value{};std::memcpy(&value,sample,sizeof(value));values[c]=value;}
            else if(format.bits==16){std::uint16_t value{};std::memcpy(&value,sample,sizeof(value));values[c]=value;}
            else values[c]=std::to_integer<unsigned>(*sample);
            }
#ifdef MEDIA_EXTENDED_CODECS
            if(transform){
                const auto scale=std::ldexp(1.,static_cast<int>(format.bits))-1.;
                for(unsigned c=0;c<format.channels;++c)values[c]/=scale;
                transform->apply(values);
                light.append(media::rec709_luminance[0]*values[0]+media::rec709_luminance[1]*values[1]+media::rec709_luminance[2]*values[2]);
            }
#endif
            for(unsigned c=0;c<format.channels;++c)stats[c].append(values[c]);
        }
        y+=height;
    }
    media::PrecisionImage result{w,h,format.channels,format.bits,index,count,
        format.floating?media::PixelDomain::floating_code:media::PixelDomain::unsigned_code,0,0,0,{}};
 #ifdef MEDIA_EXTENDED_CODECS
    if(transform){result.domain=media::PixelDomain::linear_srgb;result.bits=32;result.orientation=orientation;result.light=light.finish(media::LightBasis::icc_linear_srgb);}
#endif
    for(unsigned c=0;c<format.channels;++c)result.channel[c]=stats[c].finish();
    return result;
}
}
std::size_t decode_precision_image(std::span<const std::byte> request,std::span<std::byte> output){
    if(request.size()!=media::precision_request_bytes||media::wire_read(request,0)!=media::precision_version)
        throw std::invalid_argument("Unknown image precision request");
    const auto mode=media::wire_read(request,4);
    const bool color_managed=(mode&media::precision_color_flag)!=0;
    const auto index=mode&~media::precision_color_flag;
    if(index>=1024)throw std::invalid_argument("Precision frame index exceeds budget");
    const auto length=media::precision_get64(request,16);
    const auto handle=reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(media::precision_get64(request,8)));
    if(!handle||!length||length>media::precision_source_limit||length>std::numeric_limits<SIZE_T>::max())throw std::invalid_argument("Precision source exceeds budget");
    auto source=std::make_shared<media_worker::FileSource>(handle,length);
    LARGE_INTEGER actual{};
    if(GetFileType(handle)!=FILE_TYPE_DISK||!GetFileSizeEx(handle,&actual)||actual.QuadPart<0||
        static_cast<std::uint64_t>(actual.QuadPart)!=length)throw std::invalid_argument("Precision source identity extent mismatch");
    Mapping mapping{CreateFileMappingW(handle,nullptr,PAGE_READONLY,0,0,nullptr)};
    if(!mapping.value)throw std::runtime_error("Map precision source failed");
    View view{MapViewOfFile(mapping.value,FILE_MAP_READ,0,0,static_cast<SIZE_T>(length))};
    if(!view.value)throw std::runtime_error("Read precision source mapping failed");
    const std::span<const std::byte> bytes(static_cast<const std::byte*>(view.value),static_cast<std::size_t>(length));
    if(color_managed){
#ifdef MEDIA_EXTENDED_CODECS
        if(media::is_raw_candidate(bytes))return media::write_precision(output,media_worker::decode_camera_color(bytes,index));
        if(media_worker::modern_image_kind(bytes)!=media_worker::ModernImageKind::none)
            return media::write_precision(output,media_worker::decode_modern_color(bytes,index));
#endif
        return media::write_precision(output,wic(bytes,source,index,true));
    }
    if(media::is_raw_candidate(bytes)){
#ifdef MEDIA_EXTENDED_CODECS
        if(const auto direct=media_worker::decode_simple_dng(bytes,index))return media::write_precision(output,*direct);
        return media::write_precision(output,sensor(bytes,index));
#else
        throw std::runtime_error("Camera RAW precision requires the extended decoder build");
#endif
    }
#ifdef MEDIA_EXTENDED_CODECS
    if(media_worker::modern_image_kind(bytes)!=media_worker::ModernImageKind::none)
        return media::write_precision(output,media_worker::decode_modern_precision(bytes,index));
    if(media_worker::is_exr(bytes))return media::write_precision(output,media_worker::decode_exr_precision(bytes,index));
    if(is_precision_tiff(bytes))return media::write_precision(output,decode_precision_tiff(bytes,index));
#endif
    return media::write_precision(output,wic(bytes,source,index,false));
}
