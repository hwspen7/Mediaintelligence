#include "video_decode.hpp"
#include "video_stream.hpp"
#include "video_processing/video_intelligence.hpp"
#include "video_processing/video_sampling_clock.hpp"
#include "video_processing/video_geometry.hpp"
#include "video_processing/video_rgb_surface.hpp"
#include "video_processing/video_yuv_surface.hpp"
#include "video_processing/video_p010.hpp"
#include "video_processing/hevc_mp4_color.hpp"
#include "video_processing/vp9_color_header.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "professional_media/av_decode.hpp"
extern "C" {
#include <libswscale/swscale.h>
}
#endif
#include <mferror.h>
#include <string>
#include "execution_runtime/binary_protocol.hpp"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <bit>
#include <stdexcept>
#include <limits>
namespace {
using Microsoft::WRL::ComPtr;
void check(HRESULT hr,const char* message){if(FAILED(hr))throw std::runtime_error(message);}
struct Com {Com(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Video COM");}~Com(){CoUninitialize();}};
struct Foundation {Foundation(){check(MFStartup(MF_VERSION,MFSTARTUP_LITE),"Media Foundation startup");}~Foundation(){MFShutdown();}};
constexpr DWORD video_stream=static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
std::uint64_t read64(std::span<const std::byte> input,std::size_t offset){
    return media::wire_read(input,offset)|(static_cast<std::uint64_t>(media::wire_read(input,offset+4))<<32);
}
std::optional<media::VideoRect> aperture(IMFMediaType* type){
    for(const auto* key:{&MF_MT_MINIMUM_DISPLAY_APERTURE,&MF_MT_GEOMETRIC_APERTURE}){
        MFVideoArea area{};UINT32 size{};
        const auto hr=type->GetBlob(*key,reinterpret_cast<UINT8*>(&area),sizeof(area),&size);
        if(hr==MF_E_ATTRIBUTENOTFOUND)continue;
        check(hr,"Read video display aperture");
        if(size!=sizeof(area)||area.OffsetX.value<0||area.OffsetY.value<0||
           area.OffsetX.fract||area.OffsetY.fract||area.Area.cx<=0||area.Area.cy<=0)
            throw std::runtime_error("Unsupported video display aperture");
        return media::VideoRect{static_cast<unsigned>(area.OffsetX.value),
            static_cast<unsigned>(area.OffsetY.value),static_cast<unsigned>(area.Area.cx),
            static_cast<unsigned>(area.Area.cy)};
    }
    return {};
}
media::VideoGeometry native_geometry(IMFMediaType* type){
    UINT32 w{},h{};check(MFGetAttributeSize(type,MF_MT_FRAME_SIZE,&w,&h),"Native video geometry");
    return media::video_geometry(w,h,aperture(type));
}
media::VideoGeometry output_geometry(IMFMediaType* type,const media::VideoGeometry& native,const GUID& expected_format){
    UINT32 w{},h{};check(MFGetAttributeSize(type,MF_MT_FRAME_SIZE,&w,&h),"Video frame geometry");
    GUID format{};check(type->GetGUID(MF_MT_SUBTYPE,&format),"Video frame format");
    if(format!=expected_format)throw std::runtime_error("Unexpected video format");
    try{return media::video_output_geometry(w,h,aperture(type),native);}
    catch(const std::exception& e){
        throw std::runtime_error(std::string(e.what())+" (native "+std::to_string(native.width)+"x"+
            std::to_string(native.height)+", output "+std::to_string(w)+"x"+std::to_string(h)+")");
    }
}
// The compressed stream's explicit color metadata describes its original
// YUV samples. If unspecified, use decoded metadata, then the documented
// SD/HD matrix convention and limited-range YUV default.
UINT32 color_attribute(IMFMediaType* native,IMFMediaType* current,REFGUID key){
    UINT32 value{};
    if(SUCCEEDED(native->GetUINT32(key,&value))&&value)return value;
    value=0;
    if(SUCCEEDED(current->GetUINT32(key,&value)))return value;
    return 0;
}
media::Vp9ColorHeader read_vp9_color(IMFSourceReader* reader,IMFMediaType* native){
    check(reader->SetCurrentMediaType(video_stream,nullptr,native),"Select compressed VP9 for color probe");
    ComPtr<IMFMediaType> selected;
    check(reader->GetCurrentMediaType(video_stream,selected.GetAddressOf()),"Check compressed VP9 type");
    GUID subtype{};
    check(selected->GetGUID(MF_MT_SUBTYPE,&subtype),"Check VP9 probe subtype");
    if(subtype!=MFVideoFormat_VP90)throw std::runtime_error("VP9 color probe is not compressed");
    for(unsigned i=0;i<32;++i){
        DWORD flags{};ComPtr<IMFSample> sample;
        check(reader->ReadSample(video_stream,0,nullptr,&flags,nullptr,sample.GetAddressOf()),"Read compressed VP9 color header");
        if(flags&(MF_SOURCE_READERF_ERROR|MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED))
            throw std::runtime_error("VP9 color probe stream error");
        if(sample){
            DWORD total{};
            check(sample->GetTotalLength(&total),"Read VP9 packet extent");
            if(total<5||total>32u*1024u*1024u)throw std::runtime_error("Invalid VP9 packet extent");
            ComPtr<IMFMediaBuffer> buffer;
            check(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()),"Read VP9 packet");
            BYTE* data{};DWORD maximum{},length{};
            check(buffer->Lock(&data,&maximum,&length),"Lock VP9 packet");
            struct Unlock{IMFMediaBuffer* buffer;~Unlock(){buffer->Unlock();}} unlock{buffer.Get()};
            if(!data||length!=total||length>maximum)throw std::runtime_error("Invalid VP9 packet buffer");
            return media::parse_vp9_color_header({reinterpret_cast<const std::byte*>(data),length});
        }
        if(flags&MF_SOURCE_READERF_ENDOFSTREAM)break;
    }
    throw std::runtime_error("No initial VP9 key frame for color probe");
}
media::VideoYuvColor yuv_color(IMFMediaType* native,IMFMediaType* current,const media::VideoGeometry& geometry,
    const media::Vp9ColorHeader& header){
    using media::VideoYuvMatrix;
    const auto matrix=color_attribute(native,current,MF_MT_YUV_MATRIX);
    auto m=geometry.visible.height<=576?VideoYuvMatrix::bt601:VideoYuvMatrix::bt709;
    // A declared elementary-stream matrix takes precedence over synthesized
    // decoder/container attributes. Unknown bitstream matrix uses metadata.
    if(header.matrix)m=*header.matrix;
    else switch(matrix){
        case MFVideoTransferMatrix_Unknown:break;
        case MFVideoTransferMatrix_BT601:m=VideoYuvMatrix::bt601;break;
        case MFVideoTransferMatrix_BT709:m=VideoYuvMatrix::bt709;break;
        case MFVideoTransferMatrix_BT2020_10:
        case MFVideoTransferMatrix_BT2020_12:m=VideoYuvMatrix::bt2020;break;
        default:throw std::runtime_error("Unsupported VP9 YUV matrix "+std::to_string(matrix));
    }
    return {m,header.range};
}
void write_detail(std::span<std::byte> item,const std::array<std::byte,32*32*3>& rgb){
    if(item.size()!=media::video_sample_wire_bytes&&item.size()!=media::video_geometry_sample_wire_bytes&&item.size()!=media::video_all_frames_wire_bytes)throw std::runtime_error("Invalid video detail wire extent");
    std::copy(rgb.begin(),rgb.end(),item.begin()+media::video_rgb_detail_offset);
    for(unsigned i=0;i<32*32;++i){
        const auto p=3*i;
        const auto value=77u*std::to_integer<unsigned>(rgb[p])+150u*std::to_integer<unsigned>(rgb[p+1])+
            29u*std::to_integer<unsigned>(rgb[p+2]);
        item[media::video_detail_offset+i]=static_cast<std::byte>((value+128)/256);
    }
}
template<std::size_t N> void write_grid16(std::span<std::byte> item,std::size_t offset,const std::array<double,N>& grid){
    if(offset>item.size()||N>(item.size()-offset)/2)throw std::runtime_error("Video precise grid extent");
    for(std::size_t i=0;i<N;++i){
        media::color::unit(grid[i]);
        const auto code=static_cast<unsigned>(std::lround(grid[i]*65535.));
        item[offset+i*2]=static_cast<std::byte>(code&255u);item[offset+i*2+1]=static_cast<std::byte>(code>>8);
    }
}
void write_geometry(std::span<std::byte> item,const std::array<std::byte,media::video_geometry_side*media::video_geometry_side*3>& rgb,std::span<const double> precise={}){
    if(item.size()!=media::video_geometry_sample_wire_bytes)throw std::runtime_error("Invalid geometry packet extent");
    const auto features=media::describe_local({media::video_geometry_side,media::video_geometry_side,rgb,"video_review",{},precise});
    std::array<unsigned,3> per_scale{};
    std::vector<std::size_t> selected;
    std::vector<bool> used(features.points.size());
    for(std::size_t i=0;i<features.points.size();++i){
        const auto step=std::clamp(std::lround(features.points[i].scale*media::video_geometry_side),1l,3l);
        auto& count=per_scale[static_cast<std::size_t>(step-1)];
        if(count>=16)continue;
        ++count;selected.push_back(i);used[i]=true;
    }
    for(std::size_t i=0;i<features.points.size()&&selected.size()<media::video_geometry_point_limit;++i)
        if(!used[i])selected.push_back(i);
    if(selected.size()>media::video_geometry_point_limit)throw std::runtime_error("Geometry feature budget");
    media::wire_write(item,media::video_geometry_offset,static_cast<std::uint32_t>(selected.size()));
    for(std::size_t k=0;k<selected.size();++k){
        const auto& point=features.points[selected[k]];
        const auto offset=media::video_geometry_offset+4+k*media::video_geometry_point_bytes;
        media::wire_write(item,offset,static_cast<std::uint32_t>(std::lround(point.x*1000000)));
        media::wire_write(item,offset+4,static_cast<std::uint32_t>(std::lround(point.y*1000000)));
        media::wire_write(item,offset+8,static_cast<std::uint32_t>(std::lround(point.scale*1000000)));
        for(std::size_t d=0;d<point.descriptor.size();++d)
            item[offset+12+d]=static_cast<std::byte>(static_cast<unsigned>(static_cast<int>(point.descriptor[d])+128));
    }
}
template<class Sample>
void write_quality(std::span<std::byte> item,const media::VideoGeometry& geometry,Sample pixel){
    const auto& r=geometry.visible;
    const auto q=media::quality_detail::analyze(r.width,r.height,[&](unsigned x,unsigned y){return pixel(r.x+x,r.y+y);},{});
    const auto offset=media::video_quality_offset;
    media::wire_write(item,offset,1);
    const std::array<double,7> values{q.mean_luma,q.luma_stddev,q.laplacian_energy,q.edge_energy,
        q.flat_noise,std::min(q.block_ratio,4294.967295),q.clipped_fraction};
    for(unsigned i=0;i<values.size();++i)media::wire_write(item,offset+4+i*4,
        static_cast<std::uint32_t>(std::llround(values[i]*1000000)));
    media::wire_write(item,offset+32,static_cast<std::uint32_t>(q.noise_samples));
    media::wire_write(item,offset+36,static_cast<std::uint32_t>(q.block_samples));
    const auto& p=q.perceptual;
    const std::array<double,6> diagnostics{p.blur,p.blur_support,p.noise_mad,p.weak_grid,p.grid_support,p.ringing};
    for(unsigned i=0;i<diagnostics.size();++i)media::wire_write(item,offset+40+i*4,
        static_cast<std::uint32_t>(std::llround(diagnostics[i]*1000000)));
    media::wire_write(item,offset+64,static_cast<std::uint32_t>(p.noise_samples));
    if(item.size()==media::video_all_frames_wire_bytes){
        const auto scales=media::analyze_quality_pyramid(r.width,r.height,[&](unsigned x,unsigned y){
            return pixel(r.x+x,r.y+y);
        });
        for(unsigned k=0;k<2;++k){
            const auto start=media::video_sample_wire_bytes+k*28;
            const auto& scale=scales[k];
            const std::array<double,6> metrics{scale.blur,scale.blur_support,scale.noise,scale.weak_grid,scale.ringing,scale.edge};
            for(unsigned i=0;i<metrics.size();++i)
                media::wire_write(item,start+4*i,static_cast<std::uint32_t>(std::llround(metrics[i]*1000000)));
            media::wire_write(item,start+24,static_cast<std::uint32_t>(scale.noise_samples));
        }
    }
}
void samples_from_nv12(IMFSample* sample,IMFMediaType* native,IMFMediaType* current,
    const media::VideoGeometry& geometry,const media::Vp9ColorHeader& header,std::span<std::byte> item,bool quality){
    const auto w=geometry.width,h=geometry.height;
    const auto color=yuv_color(native,current,geometry,header);
    ComPtr<IMFMediaBuffer> buffer;
    check(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()),"NV12 frame buffer");
    const auto emit=[&](std::span<const std::byte> bytes,std::size_t pitch){
        const auto grid=media::video_nv12_grid(bytes,pitch,geometry,color);
        const auto detail=media::video_nv12_grid<32>(bytes,pitch,geometry,color);
        if(item.size()==media::video_geometry_sample_wire_bytes)
            write_geometry(item,media::video_nv12_grid<media::video_geometry_side>(bytes,pitch,geometry,color));
        if(quality)write_quality(item,geometry,[&](unsigned x,unsigned y){
            const auto l=std::to_integer<unsigned>(bytes[y*pitch+x]);
            return std::clamp((static_cast<double>(l)-(color.range==media::VideoYuvRange::limited?16:0))/(color.range==media::VideoYuvRange::limited?219:255),0.,1.);
        });
        write_detail(item,detail);
        media::wire_write(item,8,geometry.visible.width);
        media::wire_write(item,12,geometry.visible.height);
        std::copy(grid.begin(),grid.end(),item.begin()+16);
    };
    // IMF2DBuffer supplies a documented tightly packed representation;
    // avoid guessing the UV offset of a padded decoder allocation.
    ComPtr<IMF2DBuffer> two_d;
    const auto query=buffer.As(&two_d);
    if(SUCCEEDED(query)){
        DWORD length{};
        check(two_d->GetContiguousLength(&length),"NV12 packed length");
        const auto expected=static_cast<std::uint64_t>(w)*h*3/2;
        if((w&1u)||(h&1u)||length!=expected||length>64u*1024u*1024u)
            throw std::runtime_error("Unexpected NV12 packed extent");
        std::vector<std::byte> bytes(length);
        check(two_d->ContiguousCopyTo(reinterpret_cast<BYTE*>(bytes.data()),length),"Copy NV12 planes");
        emit(bytes,w);
        return;
    }
    if(query!=E_NOINTERFACE)check(query,"Query NV12 2D buffer");
    BYTE* data{};DWORD maximum{},length{};
    check(buffer->Lock(&data,&maximum,&length),"Lock NV12 buffer");
    struct Unlock{IMFMediaBuffer* buffer;~Unlock(){buffer->Unlock();}} unlock{buffer.Get()};
    if(!data||length>maximum||length>64u*1024u*1024u)throw std::runtime_error("Invalid NV12 buffer");
    UINT32 stride_bits{};LONG stride{};
    if(SUCCEEDED(current->GetUINT32(MF_MT_DEFAULT_STRIDE,&stride_bits)))stride=std::bit_cast<LONG>(stride_bits);
    else check(MFGetStrideForBitmapInfoHeader(MFVideoFormat_NV12.Data1,w,&stride),"NV12 pitch");
    if(stride<=0)throw std::runtime_error("Invalid NV12 pitch");
    emit({reinterpret_cast<const std::byte*>(data),length},static_cast<std::size_t>(stride));
}
void samples_from_p010(IMFSample* sample,IMFMediaType* native,IMFMediaType* current,
    const media::VideoGeometry& geometry,std::span<std::byte> item,bool quality,
    const std::optional<media::HevcMp4Color>& declared_color){
    using media::VideoYuvMatrix;using media::VideoYuvRange;using media::VideoTransfer;
    auto matrix=color_attribute(native,current,MF_MT_YUV_MATRIX);
    auto range=color_attribute(native,current,MF_MT_VIDEO_NOMINAL_RANGE);
    auto tf=color_attribute(native,current,MF_MT_TRANSFER_FUNCTION);
    // nclx/nclc describes the encoded sample entry, whereas MF may expose
    // synthesized SDR output attributes even for a PQ/HLG P010 surface.
    if(declared_color){
        const auto& c=*declared_color;
        switch(c.matrix){
            case 0:case 2:break;
            case 1:matrix=MFVideoTransferMatrix_BT709;break;
            case 5:case 6:matrix=MFVideoTransferMatrix_BT601;break;
            case 9:matrix=MFVideoTransferMatrix_BT2020_10;break;
            default:throw std::runtime_error("Unsupported HEVC MP4 matrix");
        }
        if(c.full_range.has_value())range=*c.full_range?MFNominalRange_0_255:MFNominalRange_16_235;
        switch(c.transfer){
            case 0:case 2:break;
            case 16:tf=MFVideoTransFunc_2084;break;
            case 18:tf=MFVideoTransFunc_HLG;break;
            case 1:case 6:case 13:case 14:case 15:tf=MFVideoTransFunc_709;break;
            default:throw std::runtime_error("Unsupported HEVC MP4 transfer function");
        }
        if((tf==MFVideoTransFunc_2084||tf==MFVideoTransFunc_HLG)&&c.primaries!=9)
            throw std::runtime_error("HDR HEVC MP4 requires declared BT.2020 primaries");
    }
    auto m=geometry.visible.height<=576?VideoYuvMatrix::bt601:VideoYuvMatrix::bt709;
    switch(matrix){
        case MFVideoTransferMatrix_Unknown:break;
        case MFVideoTransferMatrix_BT601:m=VideoYuvMatrix::bt601;break;
        case MFVideoTransferMatrix_BT709:m=VideoYuvMatrix::bt709;break;
        case MFVideoTransferMatrix_BT2020_10:case MFVideoTransferMatrix_BT2020_12:m=VideoYuvMatrix::bt2020;break;
        default:throw std::runtime_error("Unsupported P010 matrix");
    }
    if(range!=0&&range!=MFNominalRange_0_255&&range!=MFNominalRange_16_235)
        throw std::runtime_error("Unsupported P010 range");
    const auto transfer=tf==MFVideoTransFunc_2084?VideoTransfer::pq:tf==MFVideoTransFunc_HLG?VideoTransfer::hlg:VideoTransfer::sdr;
    if(transfer!=VideoTransfer::sdr&&m!=VideoYuvMatrix::bt2020)throw std::runtime_error("Unsupported HDR color metadata");
    const media::VideoYuvColor color{m,range==MFNominalRange_0_255?VideoYuvRange::full:VideoYuvRange::limited};
    const auto w=geometry.width,h=geometry.height;
    ComPtr<IMFMediaBuffer> buffer;check(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()),"P010 buffer");
    const auto emit=[&](std::span<const std::byte> bytes,std::size_t pitch){
        const auto visual=media::video_p010_precise_grid(bytes,pitch,geometry,color,transfer);
        const auto grid=media::video_review_rgb8(visual);
        const auto precise=media::video_p010_precise_grid<32>(bytes,pitch,geometry,color,transfer);
        const auto detail=media::video_review_rgb8(precise);
        write_grid16(item,media::video_precise_offset,precise);
        write_grid16(item,media::video_precise_visual_offset,visual);
        if(item.size()==media::video_geometry_sample_wire_bytes){
            const auto geometric=media::video_p010_precise_grid<media::video_geometry_side>(bytes,pitch,geometry,color,transfer);
            write_geometry(item,media::video_review_rgb8(geometric),geometric);
        }
        if(quality)write_quality(item,geometry,[&](unsigned x,unsigned y){
            const auto i=y*pitch+2u*x;
            const auto l=(std::to_integer<unsigned>(bytes[i])|(std::to_integer<unsigned>(bytes[i+1])<<8))>>6;
            return std::clamp((static_cast<double>(l)-(color.range==VideoYuvRange::limited?64:0))/(color.range==VideoYuvRange::limited?876:1023),0.,1.);
        });
        media::wire_write(item,8,geometry.visible.width);media::wire_write(item,12,geometry.visible.height);
        write_detail(item,detail);std::copy(grid.begin(),grid.end(),item.begin()+16);
        media::wire_write(item,media::video_color_offset,transfer==VideoTransfer::pq?2u:transfer==VideoTransfer::hlg?3u:1u);
    };
    ComPtr<IMF2DBuffer> two_d;const auto query=buffer.As(&two_d);
    if(SUCCEEDED(query)){
        DWORD length{};check(two_d->GetContiguousLength(&length),"P010 contiguous extent");
        if((w&1u)||(h&1u)||length!=static_cast<std::uint64_t>(w)*h*3||length>64u*1024u*1024u)
            throw std::runtime_error("Unexpected P010 packed extent");
        std::vector<std::byte> bytes(length);
        check(two_d->ContiguousCopyTo(reinterpret_cast<BYTE*>(bytes.data()),length),"Copy P010 planes");
        emit(bytes,2u*w);return;
    }
    if(query!=E_NOINTERFACE)check(query,"Query P010 2D buffer");
    BYTE* data{};DWORD maximum{},length{};
    check(buffer->Lock(&data,&maximum,&length),"Lock P010 buffer");
    struct Unlock{IMFMediaBuffer* buffer;~Unlock(){buffer->Unlock();}} unlock{buffer.Get()};
    UINT32 stride_bits{};
    if(!data||length>maximum||FAILED(current->GetUINT32(MF_MT_DEFAULT_STRIDE,&stride_bits)))
        throw std::runtime_error("P010 packed buffer lacks explicit stride");
    const auto stride=std::bit_cast<LONG>(stride_bits);
    if(stride<=0)throw std::runtime_error("Invalid P010 stride");
    emit({reinterpret_cast<const std::byte*>(data),length},static_cast<std::size_t>(stride));
}
void emit_rgb_surface(const media::VideoRgbSurface& surface,const media::VideoGeometry& geometry,
    std::span<std::byte> item,bool quality){
    const auto& visible=geometry.visible;
        media::wire_write(item,8,visible.width);media::wire_write(item,12,visible.height);
        const auto grid=media::video_rgb_grid(surface,geometry);
        const auto detail=media::video_rgb_grid<32>(surface,geometry);
        if(item.size()==media::video_geometry_sample_wire_bytes)
            write_geometry(item,media::video_rgb_grid<media::video_geometry_side>(surface,geometry));
        if(quality)write_quality(item,geometry,[&](unsigned x,unsigned y){
            const auto row=surface.row(y);const auto i=static_cast<std::size_t>(x)*4;
            return (77.*std::to_integer<unsigned>(row[i+2])+150.*std::to_integer<unsigned>(row[i+1])+29.*std::to_integer<unsigned>(row[i]))/(256*255);
        });
        write_detail(item,detail);
        std::copy(grid.begin(),grid.end(),item.begin()+16);
}
void samples_from_rgb(IMFSample* sample,IMFMediaType* type,const media::VideoGeometry& geometry,std::span<std::byte> item,bool quality){
    const auto w=geometry.width,h=geometry.height;
    ComPtr<IMFMediaBuffer> buffer;check(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()),"Video frame buffer");
    const auto emit=[&](const media::VideoRgbSurface& surface){emit_rgb_surface(surface,geometry,item,quality);};
    // Prefer the actual physical layout of the individual decoded buffer.
    // The media-type default stride describes a packed representation and
    // can differ in sign or pitch from the decoder's allocated surface.
    ComPtr<IMF2DBuffer2> surface2d;
    const auto query=buffer.As(&surface2d);
    if(SUCCEEDED(query)){
        BYTE *top{},*base{};LONG stride{};DWORD length{};
        check(surface2d->Lock2DSize(MF2DBuffer_LockFlags_Read,&top,&stride,&base,&length),
            "Lock bounded 2D video surface");
        struct Unlock2D{IMF2DBuffer2* buffer;~Unlock2D(){buffer->Unlock2D();}} unlock{surface2d.Get()};
        const auto begin=reinterpret_cast<std::uintptr_t>(base),first=reinterpret_cast<std::uintptr_t>(top);
        if(!base||!top||first<begin||first-begin>=length)
            throw std::runtime_error("Invalid 2D video scanline offset");
        emit(media::VideoRgbSurface({reinterpret_cast<const std::byte*>(base),length},
            static_cast<std::size_t>(first-begin),stride,w,h));
        return;
    }
    if(query!=E_NOINTERFACE)check(query,"Query 2D video surface");
    // Legacy packed representation; preserve the existing format metadata
    // contract when the decoder does not expose a bounded 2D surface.
    BYTE* data{};DWORD maximum{},length{};
    check(buffer->Lock(&data,&maximum,&length),"Lock video frame");
    struct Unlock {IMFMediaBuffer* buffer;~Unlock(){buffer->Unlock();}} unlock{buffer.Get()};
    UINT32 stride_bits{};
    LONG stride{};
    if(SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE,&stride_bits)))stride=std::bit_cast<LONG>(stride_bits);
    else check(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1,w,&stride),"Video stride");
    if(!data||length>maximum)throw std::runtime_error("Invalid packed video buffer");
    const auto signed_stride=static_cast<std::int64_t>(stride);
    const auto top=signed_stride<0?static_cast<std::uint64_t>(-signed_stride)*(h-1):0ull;
    if(top>=length)throw std::runtime_error("Invalid packed video top row");
    emit(media::VideoRgbSurface({reinterpret_cast<const std::byte*>(data),length},
        static_cast<std::size_t>(top),signed_stride,w,h));
}
#ifdef MEDIA_PROFESSIONAL_CODECS
std::size_t decode_professional_video(media::professional_av::Input& input,int index,
    unsigned period,unsigned limit,unsigned first,unsigned paged,std::size_t stride,bool quality,
    std::span<std::byte> response,const std::function<void(std::size_t)>& publish_page){
    namespace av=media::professional_av;
    const auto& params=input.parameters(index);
    if(!av::video_codec(params.codec_id))throw std::runtime_error("Professional video codec outside policy");
    if(params.width<=0||params.height<=0)throw std::runtime_error("Professional video header geometry");
    static_cast<void>(media::video_geometry(static_cast<unsigned>(params.width),static_cast<unsigned>(params.height)));
    const auto tb=input.time_base(index);
    if(tb.num<=0||tb.den<=0)throw std::runtime_error("Professional video time base");
    constexpr AVRational ticks{1,10000000};
    const auto d=input.duration(index);
    const auto duration=d>0?av_rescale_q(d,tb,ticks):0;
    media::VideoSamplingClock clock(period,paged?media::video_timeline_limit:limit,duration>0?static_cast<std::uint64_t>(duration):0);
    media::VideoGeometryGuard guard;
    std::optional<std::int64_t> origin;
    unsigned stored=0;
    SwsContext* scaler=nullptr;
    struct ScaleGuard{SwsContext*& p;~ScaleGuard(){if(p)sws_freeContext(p);}} scale_guard{scaler};
    std::vector<std::byte> rgb;
    const bool ended=input.decode(index,[&](const AVFrame& frame){
        if(frame.width<=0||frame.height<=0||frame.crop_left||frame.crop_top||frame.crop_right||frame.crop_bottom)
            throw std::runtime_error("Unqualified professional video crop");
        const auto w=static_cast<unsigned>(frame.width),h=static_cast<unsigned>(frame.height);
        const auto geometry=media::video_geometry(w,h);guard.observe(geometry);
        const auto transfer=frame.color_trc==AVCOL_TRC_UNSPECIFIED?params.color_trc:frame.color_trc;
        const bool hdr=transfer==AVCOL_TRC_SMPTE2084||transfer==AVCOL_TRC_ARIB_STD_B67;
        const auto pts=frame.best_effort_timestamp;
        if(pts==AV_NOPTS_VALUE)throw std::runtime_error("Professional video timestamp absent");
        const auto t=av_rescale_q(pts,tb,ticks);
        if(!origin)origin=t;
        if(t<*origin||(*origin<0&&t>std::numeric_limits<std::int64_t>::max()+*origin))
            throw std::runtime_error("Professional video timestamp extent");
        const auto point=clock.observe(t-*origin);
        if(!point||clock.count()-1<first)return true;
        if(stored==limit){
            if(!publish_page)return false;
            media::wire_write(response,0,stored|media::video_more_flag);
            publish_page(4+static_cast<std::size_t>(stored)*stride);stored=0;
        }
        const auto format=static_cast<AVPixelFormat>(frame.format);
        const auto* desc=av_pix_fmt_desc_get(format);
        if(!desc||(desc->flags&(AV_PIX_FMT_FLAG_HWACCEL|AV_PIX_FMT_FLAG_BAYER))||desc->nb_components<1)
            throw std::runtime_error("Unsupported professional video sample layout");
        bool high=hdr;
        for(unsigned c=0;c<desc->nb_components;++c)high=high||desc->comp[c].depth>8;
        // Retain the original 8-bit compatibility path, but high-depth
        // decoded video must never enter the BGRA8 converter.
        scaler=sws_getCachedContext(scaler,frame.width,frame.height,format,
            frame.width,frame.height,high?AV_PIX_FMT_RGBA64LE:AV_PIX_FMT_BGRA,SWS_BILINEAR|SWS_ACCURATE_RND,nullptr,nullptr,nullptr);
        if(!scaler)throw std::runtime_error("Professional video RGB scaler");
        if(!(desc->flags&AV_PIX_FMT_FLAG_RGB)){
            const auto space=frame.colorspace==AVCOL_SPC_UNSPECIFIED?params.color_space:frame.colorspace;
            int matrix=SWS_CS_ITU601;
            switch(space){
            case AVCOL_SPC_BT709:matrix=SWS_CS_ITU709;break;
            case AVCOL_SPC_FCC:matrix=SWS_CS_FCC;break;
            case AVCOL_SPC_BT470BG:case AVCOL_SPC_SMPTE170M:matrix=SWS_CS_ITU601;break;
            case AVCOL_SPC_SMPTE240M:matrix=SWS_CS_SMPTE240M;break;
            case AVCOL_SPC_BT2020_NCL:matrix=SWS_CS_BT2020;break;
            case AVCOL_SPC_UNSPECIFIED:matrix=h>=720?SWS_CS_ITU709:SWS_CS_ITU601;break;
            default:throw std::runtime_error("Unqualified professional video matrix");
            }
            const auto range=frame.color_range==AVCOL_RANGE_UNSPECIFIED?params.color_range:frame.color_range;
            const bool full=range==AVCOL_RANGE_JPEG||format==AV_PIX_FMT_YUVJ420P||
                format==AV_PIX_FMT_YUVJ422P||format==AV_PIX_FMT_YUVJ444P||format==AV_PIX_FMT_YUVJ440P;
            const auto* coefficients=sws_getCoefficients(matrix);
            av::check(sws_setColorspaceDetails(scaler,coefficients,full?1:0,coefficients,1,0,65536,65536),
                "Set professional video matrix");
        }
        const auto pixel_bytes=high?8u:4u;
        const auto size=static_cast<std::uint64_t>(w)*h*pixel_bytes;
        if(size>128ull*1024*1024)throw std::runtime_error("Professional video raster budget");
        rgb.resize(static_cast<std::size_t>(size));
        std::array<std::uint8_t*,4> out{reinterpret_cast<std::uint8_t*>(rgb.data()),nullptr,nullptr,nullptr};
        std::array<int,4> pitches{static_cast<int>(w*pixel_bytes),0,0,0};
        if(sws_scale(scaler,frame.data,frame.linesize,0,frame.height,out.data(),pitches.data())!=frame.height)
            throw std::runtime_error("Incomplete professional video RGB conversion");
        auto item=response.subspan(4+static_cast<std::size_t>(stored++)*stride,stride);
        media::wire_write(item,0,point->nominal_ms);media::wire_write(item,4,point->actual_ms);
        media::wire_write(item,media::video_color_offset,0);
        std::fill(item.begin()+media::video_quality_offset,item.end(),std::byte{0});
        media::wire_write(item,media::video_codec_offset,static_cast<std::uint32_t>(av::source_codec(params.codec_id)));
        media::wire_write(item,media::video_tags_offset,static_cast<std::uint32_t>(av::source_tags(input.context(),index)));
        media::wire_write(item,media::video_transfer_offset,static_cast<std::uint32_t>(av::source_transfer(transfer)));
        const unsigned hdr_metadata=(av_frame_get_side_data(&frame,AV_FRAME_DATA_MASTERING_DISPLAY_METADATA)?1u:0u)|
            (av_frame_get_side_data(&frame,AV_FRAME_DATA_CONTENT_LIGHT_LEVEL)?2u:0u)|
            (av_frame_get_side_data(&frame,AV_FRAME_DATA_DYNAMIC_HDR_PLUS)?4u:0u)|
            (av_frame_get_side_data(&frame,AV_FRAME_DATA_DOVI_METADATA)?8u:0u);
        media::wire_write(item,media::video_hdr_metadata_offset,hdr_metadata);
        unsigned source_depth=0;
        // Decoder pixel layout is independent of the RGB projection. Only
        // propagate an unambiguous source codec-parameter depth when declared.
        if(params.bits_per_raw_sample>0&&params.bits_per_raw_sample<=32)source_depth=static_cast<unsigned>(params.bits_per_raw_sample);
        media::wire_write(item,media::video_source_depth_offset,source_depth);
        if(!high){
            emit_rgb_surface(media::VideoRgbSurface(rgb,0,static_cast<std::int64_t>(w)*4,w,h),geometry,item,quality);
        }else{
            const auto primaries=frame.color_primaries==AVCOL_PRI_UNSPECIFIED?params.color_primaries:frame.color_primaries;
            const bool has_alpha=(desc->flags&AV_PIX_FMT_FLAG_ALPHA)!=0;
            const unsigned profile=transfer==AVCOL_TRC_SMPTE2084?5u:transfer==AVCOL_TRC_ARIB_STD_B67?6u:4u;
            if(hdr&&primaries!=AVCOL_PRI_BT2020)throw std::runtime_error("Professional HDR requires declared BT2020 primaries");
            if(hdr&&has_alpha)throw std::runtime_error("Unqualified professional HDR alpha association");
            const auto sample=[&](unsigned x,unsigned y){
                const auto at=(static_cast<std::size_t>(y)*w+x)*8;
                const auto code=[&](unsigned c){
                    const auto p=at+c*2;
                    return (std::to_integer<unsigned>(rgb[p])|(std::to_integer<unsigned>(rgb[p+1])<<8))/65535.;
                };
                media::color::RGB v{code(0),code(1),code(2)};
                const auto a=has_alpha?code(3):1.;
                if(hdr)return media::color::nclx_review_rgb(v,{9,static_cast<std::uint16_t>(profile==5?16:18),0,true},a);
                // SDR RGB16 uses the decoder's declared signal space. Do not
                // claim calibrated display color when metadata is absent.
                if(primaries==AVCOL_PRI_BT2020||primaries==AVCOL_PRI_SMPTE432){
                    const auto tf=transfer==AVCOL_TRC_BT709||transfer==AVCOL_TRC_SMPTE170M?1u:
                        transfer==AVCOL_TRC_LINEAR?8u:transfer==AVCOL_TRC_IEC61966_2_1?13u:
                        transfer==AVCOL_TRC_BT2020_10?14u:transfer==AVCOL_TRC_BT2020_12?15u:0u;
                    if(!tf)throw std::runtime_error("Unqualified wide-gamut SDR transfer");
                    return media::color::nclx_review_rgb(v,{static_cast<std::uint16_t>(primaries==AVCOL_PRI_BT2020?9:12),
                        static_cast<std::uint16_t>(tf),0,true},a);
                }
                for(auto& c:v)c=media::color::composite_srgb(c,a);
                return v;
            };
            const auto visual=media::video_review_grid(geometry,sample);
            const auto detail=media::video_review_grid<32>(geometry,sample);
            const auto preview=media::video_review_rgb8(visual);
            write_detail(item,media::video_review_rgb8(detail));
            std::copy(preview.begin(),preview.end(),item.begin()+16);
            write_grid16(item,media::video_precise_offset,detail);
            write_grid16(item,media::video_precise_visual_offset,visual);
            media::wire_write(item,8,w);media::wire_write(item,12,h);
            media::wire_write(item,media::video_color_offset,profile);
            if(item.size()==media::video_geometry_sample_wire_bytes){
                const auto g=media::video_review_grid<media::video_geometry_side>(geometry,sample);
                write_geometry(item,media::video_review_rgb8(g),g);
            }
            if(quality)write_quality(item,geometry,[&](unsigned x,unsigned y){
                const auto p=sample(x,y);return (77.*p[0]+150.*p[1]+29.*p[2])/256.;
            });
        }
        return true;
    });
    if(!stored||(!paged&&!ended))throw std::runtime_error("Incomplete professional video timeline");
    media::wire_write(response,0,stored|(!ended?media::video_more_flag:0u));
    return 4+static_cast<std::size_t>(stored)*stride;
}
#endif
}
std::size_t decode_video_samples(std::span<const std::byte> request,std::span<std::byte> response,const std::function<void(std::size_t)>& publish_page){
    if(request.size()!=media::video_request_bytes||media::wire_read(request,24)!=media::video_wire_version)
        throw std::invalid_argument("Invalid video request or protocol version");
    const auto period=media::wire_read(request,0),limit=media::wire_read(request,4);
    const auto first=media::wire_read(request,28),paged=media::wire_read(request,32);
    const bool all_frames=paged==media::video_all_frames_mode;
    const bool quality=paged==4||all_frames;
    const bool geometric=paged==6;
    const bool streaming=paged==2||quality||geometric;
    const auto stride=all_frames?media::video_all_frames_wire_bytes:geometric?media::video_geometry_sample_wire_bytes:media::video_sample_wire_bytes;
    if((paged>2&&!quality&&!geometric)||streaming!=static_cast<bool>(publish_page)||(streaming&&first)||(!paged&&first)||first>=media::video_timeline_limit||limit>media::video_timeline_limit-first)
        throw std::invalid_argument("Invalid video page request");
    if((all_frames?period!=media::video_all_frames_period:!media::video_period_supported(period))||!limit||limit>media::video_sample_limit||
       response.size()<4+static_cast<std::size_t>(limit)*stride)
        throw std::invalid_argument("Invalid sampling limits");
    const auto handle_value=read64(request,8),length=read64(request,16);
    if(!handle_value||handle_value>std::numeric_limits<std::uintptr_t>::max()||length<12||length>media::video_source_size_limit)
        throw std::invalid_argument("Invalid video source extent");
    const auto handle=reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle_value));
    LARGE_INTEGER size{};if(GetFileType(handle)!=FILE_TYPE_DISK||!GetFileSizeEx(handle,&size)||
        size.QuadPart<0||static_cast<std::uint64_t>(size.QuadPart)!=length)
        throw std::runtime_error("Invalid inherited video source");
    auto source=std::make_shared<media_worker::FileSource>(handle,length);
    Com com;Foundation foundation;
    ComPtr<IStream> stream;stream.Attach(new media_worker::VideoStream(source));
    std::array<char,12> header{};ULONG got{};
    check(stream->Read(header.data(),static_cast<ULONG>(header.size()),&got),"Read video header");
    if(got!=header.size())throw std::invalid_argument("Truncated video container header");
    const bool iso=header[4]=='f'&&header[5]=='t'&&header[6]=='y'&&header[7]=='p';
    const bool ebml=static_cast<unsigned char>(header[0])==0x1a&&
        static_cast<unsigned char>(header[1])==0x45&&static_cast<unsigned char>(header[2])==0xdf&&
        static_cast<unsigned char>(header[3])==0xa3;
    auto container_tags=media::SourceTagPresence::unknown;
    auto probed_transfer=media::SourceTransfer::unknown;
    unsigned probed_depth=0;
#ifdef MEDIA_PROFESSIONAL_CODECS
    {
        namespace av=media::professional_av;
        av::Input input(length,[&](std::uint64_t offset,std::span<std::byte> bytes){
            LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
            check(stream->Seek(position,STREAM_SEEK_SET,nullptr),"Seek professional video");
            ULONG actual{};check(stream->Read(bytes.data(),static_cast<ULONG>(bytes.size()),&actual),"Read professional video");
            if(actual!=bytes.size())throw std::runtime_error("Incomplete professional video read");
        });
        const auto index=input.stream(AVMEDIA_TYPE_VIDEO);
        const auto& parameters=input.parameters(index);
        container_tags=av::source_tags(input.context(),index);
        probed_transfer=av::source_transfer(parameters.color_trc);
        if(parameters.bits_per_raw_sample>0&&parameters.bits_per_raw_sample<=32)probed_depth=static_cast<unsigned>(parameters.bits_per_raw_sample);
        if((!iso&&!ebml)||!av::existing_mf_video(parameters.codec_id))
            return decode_professional_video(input,index,period,limit,first,paged,stride,quality,response,publish_page);
    }
#endif
    if(!iso&&!ebml)throw std::invalid_argument("Only ISO BMFF and EBML video containers are allowed");
    stream.Reset();
    ComPtr<IMFAttributes> attributes;check(MFCreateAttributes(attributes.GetAddressOf(),4),"Video reader attributes");
    check(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,TRUE),"CPU color conversion");
    check(attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,FALSE),"Disable hardware transforms");
    check(attributes->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA,TRUE),"Disable GPU decode");
    const auto open_reader=[&]{
        ComPtr<IStream> fresh;fresh.Attach(new media_worker::VideoStream(source));
        ComPtr<IMFByteStream> bytes;check(MFCreateMFByteStreamOnStream(fresh.Get(),bytes.GetAddressOf()),"Wrap inherited stream");
        ComPtr<IMFAttributes> byte_attributes;check(bytes.As(&byte_attributes),"Video stream attributes");
        check(byte_attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE,iso?L"video/mp4":L"video/x-matroska"),"Set video MIME");
        ComPtr<IMFSourceReader> result;
        check(MFCreateSourceReaderFromByteStream(bytes.Get(),attributes.Get(),result.GetAddressOf()),"Open video reader");
        check(result->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS),FALSE),"Disable all streams");
        check(result->SetStreamSelection(video_stream,TRUE),"Select video stream");
        return result;
    };
    auto reader=open_reader();
    ComPtr<IMFMediaType> native;
    check(reader->GetNativeMediaType(video_stream,0,native.GetAddressOf()),"Read native video type");
    GUID subtype{};check(native->GetGUID(MF_MT_SUBTYPE,&subtype),"Read video codec");
    // Explicit compressed-codec allowlist. Missing software transforms fail
    // closed at RGB negotiation; no external process or GPU fallback.
    if(subtype!=MFVideoFormat_H264&&subtype!=MFVideoFormat_HEVC&&
       subtype!=MFVideoFormat_HEVC_ES&&subtype!=MFVideoFormat_VP90&&subtype!=MFVideoFormat_AV1)
        throw std::runtime_error("Unsupported native video codec");
    const bool explicit_yuv=subtype==MFVideoFormat_VP90;
    std::optional<media::Vp9ColorHeader> vp9_color;
    if(explicit_yuv){
        vp9_color=read_vp9_color(reader.Get(),native.Get());
        // Open a fresh logical stream on the same read-only inherited handle.
        // No seek approximation, consumed sample, new file authority or fallback.
        reader.Reset();
        native.Reset();
        reader=open_reader();
        check(reader->GetNativeMediaType(video_stream,0,native.GetAddressOf()),"Read VP9 decode type");
        GUID again{};check(native->GetGUID(MF_MT_SUBTYPE,&again),"Read VP9 decode codec");
        if(again!=subtype)throw std::runtime_error("VP9 codec changed after color probe");
    }
    const bool hevc=subtype==MFVideoFormat_HEVC||subtype==MFVideoFormat_HEVC_ES;
    std::optional<media::HevcMp4Color> declared_color;
    if(iso&&hevc){
        ComPtr<IStream> metadata;metadata.Attach(new media_worker::VideoStream(source));
        declared_color=media::read_hevc_mp4_color(length,[&](std::uint64_t offset,std::span<std::byte> bytes){
            LARGE_INTEGER pos{};pos.QuadPart=static_cast<LONGLONG>(offset);
            check(metadata->Seek(pos,STREAM_SEEK_SET,nullptr),"Seek HEVC MP4 metadata");
            ULONG read_bytes{};
            check(metadata->Read(bytes.data(),static_cast<ULONG>(bytes.size()),&read_bytes),"Read HEVC MP4 metadata");
            if(read_bytes!=bytes.size())throw std::runtime_error("Truncated HEVC MP4 metadata");
        });
    }
    UINT32 profile{},transfer{};
    static_cast<void>(native->GetUINT32(MF_MT_MPEG2_PROFILE,&profile));
    static_cast<void>(native->GetUINT32(MF_MT_TRANSFER_FUNCTION,&transfer));
    const auto declared_transfer=declared_color?declared_color->transfer:0u;
    const bool hdr=declared_transfer!=0&&declared_transfer!=2?
        (declared_transfer==16||declared_transfer==18):
        (transfer==MFVideoTransFunc_2084||transfer==MFVideoTransFunc_HLG);
    if(hdr&&declared_color&&declared_color->depth!=10)throw std::runtime_error("Unsupported HDR HEVC bit depth");
    const bool high=hdr||(declared_color?declared_color->depth==10:(hevc&&profile==2));
    if(high&&explicit_yuv)throw std::runtime_error("High-bit-depth VP9 not qualified");
    const auto& output_format=high?MFVideoFormat_P010:explicit_yuv?MFVideoFormat_NV12:MFVideoFormat_RGB32;
    const auto declared=native_geometry(native.Get());
    media::VideoGeometryGuard geometry_guard;
    std::optional<media::VideoGeometry> geometry;
    ComPtr<IMFMediaType> requested;check(MFCreateMediaType(requested.GetAddressOf()),"Create video media type");
    check(requested->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video),"Set video type");
    check(requested->SetGUID(MF_MT_SUBTYPE,output_format),"Set CPU decoded format");
    const auto rgb_status=reader->SetCurrentMediaType(video_stream,nullptr,requested.Get());
    if(FAILED(rgb_status))throw std::runtime_error("CPU codec/output negotiation failed, HRESULT "+
        std::to_string(static_cast<std::uint32_t>(rgb_status)));
    ComPtr<IMFMediaType> current;
    check(reader->GetCurrentMediaType(video_stream,current.GetAddressOf()),"Read decoded video type");
    // Media Foundation may expose a nonzero composition origin for MP4.
    // Match content relative to its first decoded picture, and never sample
    // the exclusive end of a known presentation.
    PROPVARIANT duration_value{};
    const auto duration_status=reader->GetPresentationAttribute(
        static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),MF_PD_DURATION,&duration_value);
    const auto duration=SUCCEEDED(duration_status)&&duration_value.vt==VT_UI8?
        duration_value.uhVal.QuadPart:0ull;
    PropVariantClear(&duration_value);
    media::VideoSamplingClock clock(period,paged?media::video_timeline_limit:limit,duration);
    bool ended=false,more=false;
    unsigned stored{};
    // Decode in timestamp order. The resource-bound worker is terminated by
    // its controller on timeout/cancel. No silently truncated clip is returned.
    for(unsigned reads=0;reads<1000000;++reads){
        DWORD flags{};LONGLONG timestamp{};
        ComPtr<IMFSample> sample;
        check(reader->ReadSample(video_stream,0,nullptr,&flags,&timestamp,sample.GetAddressOf()),"Read video sample");
        if(flags&(MF_SOURCE_READERF_ERROR|MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED))
            throw std::runtime_error("Video stream error or native format changed");
        if(flags&MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED){
            ComPtr<IMFMediaType> updated;
            check(reader->GetCurrentMediaType(video_stream,updated.GetAddressOf()),"Read updated video type");
            // The type before the first decoded picture may be provisional.
            // Revalidate the actual output and its aperture, not the old surface.
            current=std::move(updated);
            geometry.reset();
        }
        if(sample){
            if(!geometry)geometry=output_geometry(current.Get(),declared,output_format);
            geometry_guard.observe(*geometry);
            if(const auto point=clock.observe(timestamp)){
                if(clock.count()-1>=first){
                if(stored==limit){
                    if(!publish_page){more=true;break;}
                    media::wire_write(response,0,stored|media::video_more_flag);
                    publish_page(4+static_cast<std::size_t>(stored)*stride);
                    stored=0;
                }
                auto item=response.subspan(4+static_cast<std::size_t>(stored++)*stride,stride);
                media::wire_write(item,0,point->nominal_ms);media::wire_write(item,4,point->actual_ms);
                media::wire_write(item,media::video_color_offset,0);
                std::fill(item.begin()+media::video_quality_offset,item.end(),std::byte{0});
                const auto codec=subtype==MFVideoFormat_H264?media::SourceCodec::h264:
                    (subtype==MFVideoFormat_HEVC||subtype==MFVideoFormat_HEVC_ES)?media::SourceCodec::hevc:
                    subtype==MFVideoFormat_VP90?media::SourceCodec::vp9:media::SourceCodec::av1;
                auto source_transfer=probed_transfer;
                if(declared_transfer&&declared_transfer!=2){
                    switch(declared_transfer){
                    case 16:source_transfer=media::SourceTransfer::pq;break;
                    case 18:source_transfer=media::SourceTransfer::hlg;break;
                    case 8:source_transfer=media::SourceTransfer::linear;break;
                    case 1:case 4:case 5:case 6:case 7:case 13:case 14:case 15:source_transfer=media::SourceTransfer::sdr;break;
                    default:source_transfer=media::SourceTransfer::other;break;
                    }
                }else if(transfer==MFVideoTransFunc_2084)source_transfer=media::SourceTransfer::pq;
                else if(transfer==MFVideoTransFunc_HLG)source_transfer=media::SourceTransfer::hlg;
                else if(transfer==MFVideoTransFunc_709||transfer==MFVideoTransFunc_sRGB)source_transfer=media::SourceTransfer::sdr;
                media::wire_write(item,media::video_codec_offset,static_cast<std::uint32_t>(codec));
                media::wire_write(item,media::video_tags_offset,static_cast<std::uint32_t>(container_tags));
                media::wire_write(item,media::video_transfer_offset,static_cast<std::uint32_t>(source_transfer));
                media::wire_write(item,media::video_source_depth_offset,declared_color?declared_color->depth:probed_depth);
                if(high)samples_from_p010(sample.Get(),native.Get(),current.Get(),*geometry,item,quality,declared_color);
                else if(explicit_yuv)samples_from_nv12(sample.Get(),native.Get(),current.Get(),*geometry,*vp9_color,item,quality);
                else samples_from_rgb(sample.Get(),current.Get(),*geometry,item,quality);
                }
            }
        }
        if(flags&MF_SOURCE_READERF_ENDOFSTREAM){ended=true;break;}
    }
    if((!ended&&!more)||!stored||(!paged&&more))throw std::runtime_error("Video decode did not complete");
    media::wire_write(response,0,stored|(more?media::video_more_flag:0u));
    return 4+static_cast<std::size_t>(stored)*stride;
}
