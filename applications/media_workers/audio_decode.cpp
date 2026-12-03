#include "audio_decode.hpp"
#include "video_stream.hpp"
#ifdef MEDIA_EXTENDED_CODECS
#include "extended/audio.hpp"
#endif
#include "audio_processing/audio_intelligence.hpp"
#include "video_processing/video_intelligence.hpp"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <string>
#include <wrl/client.h>
#include <limits>
#include <string_view>
#include <utility>
namespace {
using Microsoft::WRL::ComPtr;
#ifndef MEDIA_EXTENDED_CODECS
void check(HRESULT hr,const char* msg){if(FAILED(hr))throw std::runtime_error(std::string(msg)+" (HRESULT "+std::to_string(static_cast<unsigned long>(hr))+")");}
struct Com{Com(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Audio COM");}~Com(){CoUninitialize();}};
struct Foundation{Foundation(){check(MFStartup(MF_VERSION,MFSTARTUP_LITE),"Audio MF");}~Foundation(){MFShutdown();}};
 #endif
std::uint64_t read64(std::span<const std::byte> r,std::size_t offset){
    return media::wire_read(r,offset)|(static_cast<std::uint64_t>(media::wire_read(r,offset+4))<<32);
}
}
std::size_t decode_audio_samples(std::span<const std::byte> request,std::span<std::byte> response){
    if(request.size()!=media::video_request_bytes||media::wire_read(request,24)!=media::audio_wire_version||
       media::wire_read(request,32)!=media::audio_request_mode||media::wire_read(request,0)||media::wire_read(request,28)>media::audio_channel_limit)
        throw std::invalid_argument("Invalid audio request");
    const auto limit=media::wire_read(request,4);
    if(!limit||limit>media::audio_frame_limit||response.size()<media::audio_wire_header+limit*media::audio_wire_frame+media::audio_quality_bytes)
        throw std::invalid_argument("Invalid audio response budget");
    const auto handle_value=read64(request,8),length=read64(request,16);
    if(!handle_value||handle_value>std::numeric_limits<std::uintptr_t>::max()||length<12||length>16ull*1024*1024*1024)
        throw std::invalid_argument("Invalid audio source extent");
    const auto handle=reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle_value));
    LARGE_INTEGER size{};
    if(GetFileType(handle)!=FILE_TYPE_DISK||!GetFileSizeEx(handle,&size)||size.QuadPart<0||
       static_cast<std::uint64_t>(size.QuadPart)!=length)throw std::runtime_error("Invalid inherited audio handle");
    auto source=std::make_shared<media_worker::FileSource>(handle,length);
    const auto selection=media::wire_read(request,28);
#ifdef MEDIA_EXTENDED_CODECS
    // Extended builds use a single deterministic software backend for audio;
    // no external executable or filesystem path is passed to the decoder.
    const auto observation=media_worker::decode_extended_audio(source,limit,selection);
    const auto rate=observation.source_rate,output_channels=observation.channels;
#else
    Com com;Foundation foundation;
    ComPtr<IStream> stream;stream.Attach(new media_worker::VideoStream(source));
    std::array<char,64> header{};ULONG got{};
    check(stream->Read(header.data(),static_cast<ULONG>(header.size()),&got),"Read audio header");
    if(got<12)throw std::runtime_error("Truncated audio header");
    const std::string_view h(header.data(),got);
    const auto byte=[&](std::size_t at){return static_cast<unsigned char>(header[at]);};
    const bool iso=h.substr(4,4)=="ftyp"||h.substr(4,4)=="moov"||h.substr(4,4)=="mdat"||h.substr(4,4)=="wide"||h.substr(4,4)=="free";
    const bool wav=h.substr(0,4)=="RIFF"&&h.substr(8,4)=="WAVE";
    const bool flac=h.substr(0,4)=="fLaC";
    const bool ebml=byte(0)==0x1a&&byte(1)==0x45&&byte(2)==0xdf&&byte(3)==0xa3;
    const bool ogg=h.substr(0,4)=="OggS";
    const bool asf=h.size()>=16&&h.substr(0,16)==std::string_view("\x30\x26\xb2\x75\x8e\x66\xcf\x11\xa6\xd9\x00\xaa\x00\x62\xce\x6c",16);
    const bool adts=byte(0)==255&&(byte(1)&0xf6u)==0xf0u;
    const bool mp3=h.substr(0,3)=="ID3"||(byte(0)==255&&(byte(1)&224u)==224u&&!adts);
    const wchar_t* mime=iso?L"video/mp4":wav?L"audio/wav":flac?L"audio/flac":
        ebml?L"video/x-matroska":ogg?L"audio/ogg":asf?L"audio/x-ms-wma":adts?L"audio/aac":mp3?L"audio/mpeg":nullptr;
    if(!mime)throw std::runtime_error("Unsupported audio container: no trusted native decoder route");
    stream.Reset();stream.Attach(new media_worker::VideoStream(source));
    ComPtr<IMFByteStream> bytes;check(MFCreateMFByteStreamOnStream(stream.Get(),bytes.GetAddressOf()),"Audio byte stream");
    ComPtr<IMFAttributes> attrs;check(bytes.As(&attrs),"Audio byte attributes");
    check(attrs->SetString(MF_BYTESTREAM_CONTENT_TYPE,mime),"Audio content type");
    ComPtr<IMFAttributes> settings;check(MFCreateAttributes(settings.GetAddressOf(),1),"Audio settings");
    check(settings->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,FALSE),"Disable hardware transforms");
    ComPtr<IMFSourceReader> reader;check(MFCreateSourceReaderFromByteStream(bytes.Get(),settings.Get(),reader.GetAddressOf()),"Open audio");
    // Enumerate real stream indices before selecting an audio track.
    // A silent video is not an audio decoder failure.
    DWORD audio=0;
    ComPtr<IMFMediaType> native;
    bool found=false;
    for(DWORD index=0;index<64;++index){
        ComPtr<IMFMediaType> candidate;
        const auto hr=reader->GetNativeMediaType(index,0,candidate.GetAddressOf());
        if(hr==MF_E_INVALIDSTREAMNUMBER)break;
        check(hr,"Read native stream type");
        GUID major{};check(candidate->GetGUID(MF_MT_MAJOR_TYPE,&major),"Stream major type");
        if(major==MFMediaType_Audio){audio=index;native=std::move(candidate);found=true;break;}
    }
    if(!found)throw std::runtime_error("No audio track detected within stream budget");
    check(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS),FALSE),"Disable all streams");
    check(reader->SetStreamSelection(audio,TRUE),"Select audio track");
    GUID subtype{};check(native->GetGUID(MF_MT_SUBTYPE,&subtype),"Audio subtype");
    if(subtype!=MFAudioFormat_PCM&&subtype!=MFAudioFormat_Float&&subtype!=MFAudioFormat_AAC&&
       subtype!=MFAudioFormat_MP3&&subtype!=MFAudioFormat_MPEG&&subtype!=MFAudioFormat_FLAC&&
       subtype!=MFAudioFormat_ALAC&&subtype!=MFAudioFormat_Opus&&subtype!=MFAudioFormat_ADTS&&
       subtype!=MFAudioFormat_WMAudioV8&&subtype!=MFAudioFormat_WMAudioV9&&subtype!=MFAudioFormat_WMAudio_Lossless&&
       subtype!=MFAudioFormat_Dolby_AC3&&subtype!=MFAudioFormat_Dolby_DDPlus)
        throw std::runtime_error("Unsupported audio codec");
    UINT32 rate{},channels{};
    check(native->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,&rate),"Audio sample rate");
    check(native->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS,&channels),"Audio channels");
    if(selection>channels||!channels||channels>media::audio_channel_limit)throw std::invalid_argument("Audio channel unavailable");
    const auto output_channels=selection?1u:channels;
    media::AudioFingerprintBuilder builder(rate,output_channels,limit);
    ComPtr<IMFMediaType> requested;check(MFCreateMediaType(requested.GetAddressOf()),"PCM type");
    check(requested->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio),"PCM major type");
    check(requested->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_PCM),"PCM subtype");
    check(requested->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,rate),"PCM rate");
    check(requested->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,channels),"PCM channels");
    check(requested->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16),"PCM depth");
    check(requested->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,channels*2),"PCM alignment");
    check(requested->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,channels*2*rate),"PCM byte rate");
    check(reader->SetCurrentMediaType(audio,nullptr,requested.Get()),"Negotiate PCM");
    const auto validate=[&]{
        ComPtr<IMFMediaType> type;check(reader->GetCurrentMediaType(audio,type.GetAddressOf()),"Read PCM type");
        GUID codec{};UINT32 r{},c{},bits{};
        check(type->GetGUID(MF_MT_SUBTYPE,&codec),"PCM codec");
        check(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,&r),"PCM rate");
        check(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS,&c),"PCM channels");
        check(type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,&bits),"PCM depth");
        if(codec!=MFAudioFormat_PCM||r!=rate||c!=channels||bits!=16)throw std::runtime_error("PCM format changed");
    };
    validate();bool ended=false;
    for(unsigned reads=0;reads<1000000;++reads){
        DWORD flags{};ComPtr<IMFSample> sample;
        check(reader->ReadSample(audio,0,nullptr,&flags,nullptr,sample.GetAddressOf()),"Read audio");
        if(flags&(MF_SOURCE_READERF_ERROR|MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED|MF_SOURCE_READERF_STREAMTICK))
            throw std::runtime_error("Audio discontinuity or stream error");
        if(flags&MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)validate();
        if(sample){
            ComPtr<IMFMediaBuffer> buffer;check(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()),"PCM buffer");
            BYTE* data{};DWORD maximum{},len{};
            check(buffer->Lock(&data,&maximum,&len),"Lock PCM");
            struct Unlock{IMFMediaBuffer* b;~Unlock(){b->Unlock();}} unlock{buffer.Get()};
            if(!data||len>maximum||len>16u*1024u*1024u)throw std::runtime_error("Invalid PCM buffer");
            if(selection){
                const auto stride=2u*channels;
                if(len%stride)throw std::runtime_error("Misaligned channel PCM");
                // One selected channel, still inside the isolated worker.
                std::array<std::byte,8192> channel_pcm{};
                std::size_t used{};
                for(std::size_t at=0;at<len;at+=stride){
                    const auto offset=at+2u*(selection-1);
                    channel_pcm[used++]=static_cast<std::byte>(data[offset]);
                    channel_pcm[used++]=static_cast<std::byte>(data[offset+1]);
                    if(used==channel_pcm.size()){builder.append(channel_pcm);used=0;}
                }
                if(used)builder.append(std::span<const std::byte>(channel_pcm).first(used));
            }else builder.append({reinterpret_cast<const std::byte*>(data),len});
        }
        if(flags&MF_SOURCE_READERF_ENDOFSTREAM){ended=true;break;}
    }
    if(!ended)throw std::runtime_error("Audio decode did not complete");
    const auto observation=builder.finish();
#endif
    media::wire_write(response,0,static_cast<std::uint32_t>(observation.frames.size()));
    media::wire_write(response,4,rate);media::wire_write(response,8,output_channels);
    media::wire_write(response,12,static_cast<std::uint32_t>(observation.input_frames));
    media::wire_write(response,16,static_cast<std::uint32_t>(observation.input_frames>>32));
    media::wire_write(response,20,static_cast<std::uint32_t>(observation.clipped_samples));
    media::wire_write(response,24,static_cast<std::uint32_t>(observation.clipped_samples>>32));
    media::wire_write(response,28,static_cast<std::uint32_t>(std::lround(observation.rms*1000000)));
    media::wire_write(response,32,static_cast<std::uint32_t>(std::lround(observation.peak_amplitude*1000000)));
    for(std::size_t i=0;i<observation.frames.size();++i){
        const auto& frame=observation.frames[i];
        auto out=response.subspan(media::audio_wire_header+i*media::audio_wire_frame,media::audio_wire_frame);
        out[0]=static_cast<std::byte>(frame.informative?1:0);
        out[1]=static_cast<std::byte>(frame.peak&255u);out[2]=static_cast<std::byte>(frame.peak>>8);
        for(unsigned j=0;j<media::audio_bands;++j)out[j+3]=static_cast<std::byte>(frame.bands[j]);
    }
    const auto offset=media::audio_wire_header+observation.frames.size()*media::audio_wire_frame;
    auto quality=response.subspan(offset,media::audio_quality_bytes);
    const auto put=[&](std::size_t index,double value,bool signed_value=false){
        media::wire_write(quality,index*4,static_cast<std::uint32_t>(std::llround((value+(signed_value?1.:0.))*1000000)));
    };
    const auto& cq=observation.channel_quality;
    put(0,cq.downmix_rms);put(1,cq.cancellation_ratio);
    for(unsigned j=0;j<media::audio_channel_limit;++j){
        const auto& c=cq.channel[j];const auto k=2+8*j;
        put(k,c.rms);put(k+1,c.peak);put(k+2,c.dc,true);put(k+3,c.difference_rms);
        put(k+4,c.quiet_fraction);put(k+5,c.clipped_fraction);put(k+6,c.block_rms_min);put(k+7,c.block_rms_max);
    }
    for(std::size_t j=0;j<cq.correlation.size();++j)put(2+8*media::audio_channel_limit+j,cq.correlation[j],true);
    return offset+media::audio_quality_bytes;
}
