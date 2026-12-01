#include "video_decode.hpp"
#include "video_stream.hpp"
#include "media/video_intelligence.hpp"
#include "media/video_sampling_clock.hpp"
#include "media/binary_protocol.hpp"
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
void samples_from_rgb(IMFSample* sample,IMFMediaType* type,std::span<std::byte> item){
    UINT32 w{},h{};check(MFGetAttributeSize(type,MF_MT_FRAME_SIZE,&w,&h),"Video frame geometry");
    if(!w||!h||w>8192||h>8192||static_cast<std::uint64_t>(w)*h*4>64ull*1024*1024)
        throw std::runtime_error("Video geometry exceeds policy");
    GUID format{};check(type->GetGUID(MF_MT_SUBTYPE,&format),"Video frame format");
    if(format!=MFVideoFormat_RGB32)throw std::runtime_error("Unexpected video format");
    ComPtr<IMFMediaBuffer> buffer;check(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()),"Video frame buffer");
    BYTE* data{};DWORD maximum{},length{};
    check(buffer->Lock(&data,&maximum,&length),"Lock video frame");
    struct Unlock {IMFMediaBuffer* buffer;~Unlock(){buffer->Unlock();}} unlock{buffer.Get()};
    UINT32 stride_bits{};
    LONG stride{};
    if(SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE,&stride_bits)))stride=std::bit_cast<LONG>(stride_bits);
    else check(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1,w,&stride),"Video stride");
    const auto signed_stride=static_cast<std::int64_t>(stride);
    const auto pitch=static_cast<std::uint64_t>(signed_stride<0?-signed_stride:signed_stride);
    if(!data||length>maximum||pitch<static_cast<std::uint64_t>(w)*4||
       pitch*h>length||pitch*h>64ull*1024*1024)throw std::runtime_error("Invalid video stride or buffer length");
    media::wire_write(item,8,w);media::wire_write(item,12,h);
    constexpr unsigned side=media::visual_grid_side;
    for(unsigned gy=0;gy<side;++gy)for(unsigned gx=0;gx<side;++gx){
        const auto x0=gx*w/side,x1=std::max(x0+1,(gx+1)*w/side);
        const auto y0=gy*h/side,y1=std::max(y0+1,(gy+1)*h/side);
        std::array<std::uint64_t,3> sums{};
        for(unsigned y=y0;y<y1;++y){
            const auto row=stride<0?h-1-y:y;
            const auto* pixels=data+static_cast<std::size_t>(pitch*row);
            for(unsigned x=x0;x<x1;++x){
                const auto p=static_cast<std::size_t>(x)*4;
                sums[0]+=pixels[p+2];sums[1]+=pixels[p+1];sums[2]+=pixels[p];
            }
        }
        const auto count=static_cast<std::uint64_t>(x1-x0)*(y1-y0);
        for(unsigned c=0;c<3;++c)item[16+(gy*side+gx)*3+c]=static_cast<std::byte>((sums[c]+count/2)/count);
    }
}
}
std::size_t decode_video_samples(std::span<const std::byte> request,std::span<std::byte> response){
    if(request.size()!=media::video_request_bytes)throw std::invalid_argument("Invalid video request");
    const auto period=media::wire_read(request,0),limit=media::wire_read(request,4);
    if((period!=1000&&period!=5000)||!limit||limit>media::video_sample_limit||
       response.size()<4+static_cast<std::size_t>(limit)*media::video_sample_wire_bytes)
        throw std::invalid_argument("Invalid sampling limits");
    const auto handle_value=read64(request,8),length=read64(request,16);
    if(!handle_value||handle_value>std::numeric_limits<std::uintptr_t>::max()||length<12||length>16ull*1024*1024*1024)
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
    if(got!=header.size()||header[4]!='f'||header[5]!='t'||header[6]!='y'||header[7]!='p')
        throw std::invalid_argument("Only ISO BMFF video is supported");
    LARGE_INTEGER zero{};check(stream->Seek(zero,STREAM_SEEK_SET,nullptr),"Rewind video");
    ComPtr<IMFByteStream> bytes;check(MFCreateMFByteStreamOnStream(stream.Get(),bytes.GetAddressOf()),"Wrap inherited stream");
    ComPtr<IMFAttributes> byte_attributes;check(bytes.As(&byte_attributes),"Video stream attributes");
    check(byte_attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE,L"video/mp4"),"Set video MIME");
    ComPtr<IMFAttributes> attributes;check(MFCreateAttributes(attributes.GetAddressOf(),4),"Video reader attributes");
    check(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,TRUE),"CPU color conversion");
    check(attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,FALSE),"Disable hardware transforms");
    check(attributes->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA,TRUE),"Disable GPU decode");
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromByteStream(bytes.Get(),attributes.Get(),reader.GetAddressOf()),"Open video reader");
    check(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS),FALSE),"Disable all streams");
    check(reader->SetStreamSelection(video_stream,TRUE),"Select video stream");
    ComPtr<IMFMediaType> native;
    check(reader->GetNativeMediaType(video_stream,0,native.GetAddressOf()),"Read native video type");
    GUID subtype{};check(native->GetGUID(MF_MT_SUBTYPE,&subtype),"Read video codec");
    if(subtype!=MFVideoFormat_H264)throw std::runtime_error("Only H.264 video is supported");
    ComPtr<IMFMediaType> requested;check(MFCreateMediaType(requested.GetAddressOf()),"Create video media type");
    check(requested->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video),"Set video type");
    check(requested->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_RGB32),"Set RGB32 type");
    check(reader->SetCurrentMediaType(video_stream,nullptr,requested.Get()),"Configure RGB32 video");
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
    media::VideoSamplingClock clock(period,limit,duration);
    bool ended=false;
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
            UINT32 aw{},ah{},bw{},bh{};GUID format{};
            check(MFGetAttributeSize(current.Get(),MF_MT_FRAME_SIZE,&aw,&ah),"Original geometry");
            check(MFGetAttributeSize(updated.Get(),MF_MT_FRAME_SIZE,&bw,&bh),"Updated geometry");
            check(updated->GetGUID(MF_MT_SUBTYPE,&format),"Updated video format");
            if(aw!=bw||ah!=bh||format!=MFVideoFormat_RGB32)throw std::runtime_error("Video output geometry changed");
            current=std::move(updated);
        }
        if(sample){
            if(const auto point=clock.observe(timestamp)){
                auto item=response.subspan(4+static_cast<std::size_t>(clock.count()-1)*media::video_sample_wire_bytes,media::video_sample_wire_bytes);
                media::wire_write(item,0,point->nominal_ms);media::wire_write(item,4,point->actual_ms);
                samples_from_rgb(sample.Get(),current.Get(),item);
            }
        }
        if(flags&MF_SOURCE_READERF_ENDOFSTREAM){ended=true;break;}
    }
    const auto count=clock.count();
    if(!ended||!count)throw std::runtime_error("Video decode did not complete");
    media::wire_write(response,0,count);
    return 4+static_cast<std::size_t>(count)*media::video_sample_wire_bytes;
}
