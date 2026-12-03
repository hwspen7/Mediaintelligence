#include "audio_decode.hpp"
#include "video_stream.hpp"
#include "audio_processing/audio_intelligence.hpp"
#include "audio_processing/native_wave.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "professional_media/native_flac.hpp"
#include "professional_media/av_decode.hpp"
#endif
#include "video_processing/video_intelligence.hpp"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <limits>
#include <string_view>
namespace {
using Microsoft::WRL::ComPtr;
void check(HRESULT hr,const char* msg){if(FAILED(hr))throw std::runtime_error(msg);}
struct Com{Com(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Audio COM");}~Com(){CoUninitialize();}};
struct Foundation{Foundation(){check(MFStartup(MF_VERSION,MFSTARTUP_LITE),"Audio MF");}~Foundation(){MFShutdown();}};
std::uint64_t read64(std::span<const std::byte> r,std::size_t offset){
    return media::wire_read(r,offset)|(static_cast<std::uint64_t>(media::wire_read(r,offset+4))<<32);
}
std::size_t encode_observation(const media::AudioObservation& observation,std::span<std::byte> response){
    media::wire_write(response,0,static_cast<std::uint32_t>(observation.frames.size()));
    media::wire_write(response,4,observation.source_rate);media::wire_write(response,8,observation.channels);
    media::wire_write(response,12,static_cast<std::uint32_t>(observation.input_frames));
    media::wire_write(response,16,static_cast<std::uint32_t>(observation.input_frames>>32));
    media::wire_write(response,20,static_cast<std::uint32_t>(observation.clipped_samples));
    media::wire_write(response,24,static_cast<std::uint32_t>(observation.clipped_samples>>32));
    media::audio_put_double(response,28,observation.rms);
    media::audio_put_double(response,36,observation.peak_amplitude);
    for(std::size_t i=0;i<observation.frames.size();++i){
        const auto& frame=observation.frames[i];
        auto out=response.subspan(media::audio_wire_header+i*media::audio_wire_frame,media::audio_wire_frame);
        out[0]=static_cast<std::byte>(frame.informative?1:0);
        out[1]=static_cast<std::byte>(frame.peak&255u);out[2]=static_cast<std::byte>(frame.peak>>8);
        for(unsigned j=0;j<media::audio_bands;++j)out[j+3]=static_cast<std::byte>(frame.bands[j]);
    }
    const auto offset=media::audio_wire_header+observation.frames.size()*media::audio_wire_frame;
    auto quality=response.subspan(offset,media::audio_quality_bytes);
    const auto put=[&](std::size_t index,double value,bool = false){
        media::audio_put_double(quality,index*8,value);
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
    Com com;Foundation foundation;
    ComPtr<IStream> stream;stream.Attach(new media_worker::VideoStream(source));
    std::array<char,12> header{};ULONG got{};
    check(stream->Read(header.data(),static_cast<ULONG>(header.size()),&got),"Read audio header");
    if(got!=header.size())throw std::runtime_error("Truncated audio header");
    const std::string_view h(header.data(),header.size());
    const bool iso=h.substr(4,4)=="ftyp",
        wav=(h.substr(0,4)=="RIFF"||h.substr(0,4)=="RF64")&&h.substr(8,4)=="WAVE";
    if(wav){
        const auto read=[&](std::uint64_t offset,std::span<std::byte> buffer){
            if(offset>length||buffer.size()>length-offset||buffer.size()>std::numeric_limits<ULONG>::max())
                throw std::runtime_error("WAVE read outside source");
            LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
            check(stream->Seek(position,STREAM_SEEK_SET,nullptr),"Seek native WAVE");
            ULONG actual{};
            check(stream->Read(buffer.data(),static_cast<ULONG>(buffer.size()),&actual),"Read native WAVE");
            if(actual!=buffer.size())throw std::runtime_error("Incomplete native WAVE read");
        };
        const auto format=media::wave::parse(length,read);
        const auto selection=media::wire_read(request,28);
        if(selection>format.channels)throw std::invalid_argument("WAVE channel unavailable");
        media::AudioFingerprintBuilder builder(format.rate,selection?1u:format.channels,limit);
        media::wave::decode(format,read,[&](const auto& values){
            if(selection){
                std::array<double,media::audio_channel_limit> selected{};
                selected[0]=values[selection-1];builder.append_frame(selected);
            }else builder.append_frame(values);
        });
        return encode_observation(builder.finish(),response);
    }
    const bool mp3=h.substr(0,3)=="ID3"||(static_cast<unsigned char>(header[0])==255&&
        (static_cast<unsigned char>(header[1])&224u)==224u);
    const bool flac=h.substr(0,4)=="fLaC";
#ifdef MEDIA_PROFESSIONAL_CODECS
    if(flac){
        const auto read=[&](std::uint64_t offset,std::span<std::byte> bytes){
            if(offset>length||bytes.size()>length-offset||bytes.size()>std::numeric_limits<ULONG>::max())
                throw std::runtime_error("FLAC read outside inherited source");
            LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
            check(stream->Seek(position,STREAM_SEEK_SET,nullptr),"Seek native FLAC");
            ULONG actual{};
            check(stream->Read(bytes.data(),static_cast<ULONG>(bytes.size()),&actual),"Read native FLAC");
            if(actual!=bytes.size())throw std::runtime_error("Incomplete FLAC read");
        };
        const auto decoded=media::native_flac::decode(length,read,media::wire_read(request,28),limit);
        return encode_observation(decoded.observation,response);
    }
#endif
#ifdef MEDIA_PROFESSIONAL_CODECS
    if(!wav&&!flac&&!mp3){
        namespace av=media::professional_av;
        av::Input input(length,[&](std::uint64_t offset,std::span<std::byte> bytes){
            LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
            check(stream->Seek(position,STREAM_SEEK_SET,nullptr),"Seek professional audio");
            ULONG actual{};check(stream->Read(bytes.data(),static_cast<ULONG>(bytes.size()),&actual),"Read professional audio");
            if(actual!=bytes.size())throw std::runtime_error("Incomplete professional audio read");
        });
        const auto index=input.stream(AVMEDIA_TYPE_AUDIO);
        const auto& p=input.parameters(index);
        if(!av::audio_codec(p.codec_id)||p.sample_rate<8000||p.sample_rate>192000||
            p.ch_layout.nb_channels<1||p.ch_layout.nb_channels>static_cast<int>(media::audio_channel_limit))
            throw std::runtime_error("Professional audio codec or geometry outside policy");
        const auto rate=static_cast<unsigned>(p.sample_rate),channels=static_cast<unsigned>(p.ch_layout.nb_channels);
        const auto selection=media::wire_read(request,28);
        if(selection>channels)throw std::runtime_error("Professional audio channel unavailable");
        media::AudioFingerprintBuilder builder(rate,selection?1u:channels,limit);
        const auto sample=[](const std::uint8_t* bytes,AVSampleFormat format){
            switch(format){
            case AV_SAMPLE_FMT_U8:return (static_cast<double>(*bytes)-128.)/128.;
            case AV_SAMPLE_FMT_S16:{std::int16_t v{};std::memcpy(&v,bytes,sizeof(v));return v/32768.;}
            case AV_SAMPLE_FMT_S32:{std::int32_t v{};std::memcpy(&v,bytes,sizeof(v));return v/2147483648.;}
            case AV_SAMPLE_FMT_S64:{std::int64_t v{};std::memcpy(&v,bytes,sizeof(v));return std::ldexp(static_cast<double>(v),-63);}
            case AV_SAMPLE_FMT_FLT:{float v{};std::memcpy(&v,bytes,sizeof(v));return static_cast<double>(v);}
            case AV_SAMPLE_FMT_DBL:{double v{};std::memcpy(&v,bytes,sizeof(v));return v;}
            default:throw std::runtime_error("Unsupported decoded professional audio sample type");
            }
        };
        if(!input.decode(index,[&](const AVFrame& f){
            if(f.sample_rate!=static_cast<int>(rate)||f.ch_layout.nb_channels!=static_cast<int>(channels)||
                f.nb_samples<=0||f.nb_samples>1048576||!f.extended_data)
                throw std::runtime_error("Professional audio format changed");
            const auto format=static_cast<AVSampleFormat>(f.format);
            const auto packed=av_get_packed_sample_fmt(format);
            const auto bytes=av_get_bytes_per_sample(packed);
            const bool planar=av_sample_fmt_is_planar(format)!=0;
            if(bytes<=0||bytes>8||f.linesize[0]<=0||
                static_cast<std::uint64_t>(f.nb_samples)*static_cast<unsigned>(bytes)*(planar?1u:channels)>static_cast<unsigned>(f.linesize[0]))
                throw std::runtime_error("Professional audio plane extent");
            for(int i=0;i<f.nb_samples;++i){
                std::array<double,media::audio_channel_limit> values{};
                for(unsigned c=0;c<channels;++c){
                    const auto* data=f.extended_data[planar?c:0u];
                    if(!data)throw std::runtime_error("Missing professional audio plane");
                    const auto at=(static_cast<std::size_t>(i)*(planar?1u:channels)+(planar?0u:c))*static_cast<unsigned>(bytes);
                    const auto value=sample(data+at,packed);
                    if(!std::isfinite(value))throw std::runtime_error("Nonfinite professional audio sample");
                    // Normalized listening/quality domain. Overshoot is
                    // saturated, not represented as lossless native evidence.
                    values[c]=std::clamp(value,-1.,1.);
                }
                if(selection){values[0]=values[selection-1];}
                builder.append_frame(values);
            }
            return true;
        }))throw std::runtime_error("Incomplete professional audio decode");
        return encode_observation(builder.finish(),response);
    }
#endif
    if(!iso&&!wav&&!mp3&&!flac)throw std::runtime_error("Unsupported audio container");
    stream.Reset();stream.Attach(new media_worker::VideoStream(source));
    ComPtr<IMFByteStream> bytes;check(MFCreateMFByteStreamOnStream(stream.Get(),bytes.GetAddressOf()),"Audio byte stream");
    ComPtr<IMFAttributes> attrs;check(bytes.As(&attrs),"Audio byte attributes");
    check(attrs->SetString(MF_BYTESTREAM_CONTENT_TYPE,iso?L"video/mp4":wav?L"audio/wav":
        flac?L"audio/flac":L"audio/mpeg"),"Audio content type");
    ComPtr<IMFAttributes> settings;check(MFCreateAttributes(settings.GetAddressOf(),1),"Audio settings");
    check(settings->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,FALSE),"Disable hardware transforms");
    ComPtr<IMFSourceReader> reader;check(MFCreateSourceReaderFromByteStream(bytes.Get(),settings.Get(),reader.GetAddressOf()),"Open audio");
    constexpr DWORD audio=static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    check(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS),FALSE),"Disable all streams");
    check(reader->SetStreamSelection(audio,TRUE),"Select audio track");
    ComPtr<IMFMediaType> native;check(reader->GetNativeMediaType(audio,0,native.GetAddressOf()),"Native audio type");
    GUID subtype{};check(native->GetGUID(MF_MT_SUBTYPE,&subtype),"Audio subtype");
    if(subtype!=MFAudioFormat_PCM&&subtype!=MFAudioFormat_AAC&&subtype!=MFAudioFormat_MP3&&
       subtype!=MFAudioFormat_FLAC&&subtype!=MFAudioFormat_Float)
        throw std::runtime_error("Unsupported audio codec");
    UINT32 rate{},channels{};
    check(native->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,&rate),"Audio sample rate");
    check(native->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS,&channels),"Audio channels");
    const auto selection=media::wire_read(request,28);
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
    return encode_observation(builder.finish(),response);
}