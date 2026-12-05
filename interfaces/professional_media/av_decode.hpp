#pragma once
#include "storage_engine/media_codec.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <utility>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <span>
#include <array>
#include <vector>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/dict.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
#include <libavutil/mathematics.h>
}
namespace media::professional_av {
inline void check(int status,const char* operation){
    if(status<0){
        std::array<char,AV_ERROR_MAX_STRING_SIZE> detail{};
        av_strerror(status,detail.data(),detail.size());
        throw std::runtime_error(std::string(operation)+": "+detail.data());
    }
}
using Reader=std::function<void(std::uint64_t,std::span<std::byte>)>;
class Input {
    Reader reader_;
    std::uint64_t length_,pos_{};
    AVIOContext* io_{};
    AVFormatContext* context_{};
    bool read_failed_{};
    static int read_packet(void* opaque,std::uint8_t* data,int size) noexcept{
        auto& self=*static_cast<Input*>(opaque);
        try{
            if(!data||size<=0||self.pos_>self.length_)return AVERROR(EINVAL);
            const auto n=static_cast<std::size_t>(std::min<std::uint64_t>(static_cast<unsigned>(size),self.length_-self.pos_));
            if(!n)return AVERROR_EOF;
            self.reader_(self.pos_,{reinterpret_cast<std::byte*>(data),n});self.pos_+=n;
            return static_cast<int>(n);
        }catch(...){self.read_failed_=true;return AVERROR(EIO);}
    }
    static std::int64_t seek(void* opaque,std::int64_t offset,int whence) noexcept{
        auto& self=*static_cast<Input*>(opaque);
        whence&=~AVSEEK_FORCE;
        if(whence==AVSEEK_SIZE)return static_cast<std::int64_t>(self.length_);
        std::uint64_t base=0;
        if(whence==SEEK_CUR)base=self.pos_;
        else if(whence==SEEK_END)base=self.length_;
        else if(whence!=SEEK_SET)return AVERROR(EINVAL);
        if(offset<0){
            const auto n=static_cast<std::uint64_t>(-(offset+1))+1;
            if(n>base)return AVERROR(EINVAL);
            base-=n;
        }else{
            const auto n=static_cast<std::uint64_t>(offset);
            if(n>self.length_-base)return AVERROR(EINVAL);
            base+=n;
        }
        self.pos_=base;return static_cast<std::int64_t>(base);
    }
    // Demuxer secondary opens (playlists, references, attachments, etc.)
    // must never acquire new file or network authority.
    static int deny_open(AVFormatContext*,AVIOContext**,const char*,int,AVDictionary**) noexcept{
        return AVERROR(EACCES);
    }
    void cleanup() noexcept{
        if(context_)avformat_close_input(&context_);
        if(io_){av_freep(&io_->buffer);avio_context_free(&io_);}
    }
public:
    Input(std::uint64_t length,Reader reader):reader_(std::move(reader)),length_(length){
        if(!reader_||length<12||length>16ull*1024*1024*1024)throw std::runtime_error("Professional AV source extent");
        try{
            auto* buffer=static_cast<unsigned char*>(av_malloc(65536));
            if(!buffer)throw std::bad_alloc{};
            io_=avio_alloc_context(buffer,65536,0,this,read_packet,nullptr,seek);
            if(!io_){av_free(buffer);throw std::bad_alloc{};}
            io_->seekable=AVIO_SEEKABLE_NORMAL;
            context_=avformat_alloc_context();
            if(!context_)throw std::bad_alloc{};
            context_->pb=io_;context_->flags|=AVFMT_FLAG_CUSTOM_IO;
            context_->io_open=deny_open;context_->max_streams=32;
            context_->probesize=8*1024*1024;context_->max_analyze_duration=5*AV_TIME_BASE;
            context_->error_recognition=AV_EF_CRCCHECK|AV_EF_EXPLODE;
            // Only self-contained media demuxers. No concat, HLS, DASH,
            // image sequences, script, device or external protocol inputs.
            AVDictionary* options=nullptr;
            struct Dict{AVDictionary** p;~Dict(){av_dict_free(p);}} dict{&options};
            check(av_dict_set(&options,"format_whitelist",
                "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,asf,mpeg,mpegts,flv,ogg,aiff,au,caf,ac3,eac3,dts,wv,ape,tta,mp3,aac,flac,wav",0),"Set demuxer policy");
            check(avformat_open_input(&context_,nullptr,nullptr,&options),"Open inherited AV source");
            if(read_failed_)throw std::runtime_error("Inherited AV read failed");
            check(avformat_find_stream_info(context_,nullptr),"Inspect AV stream");
            if(read_failed_||!context_->nb_streams||context_->nb_streams>32)
                throw std::runtime_error("Incomplete AV stream information");
        }catch(...){cleanup();throw;}
    }
    Input(const Input&)=delete;Input& operator=(const Input&)=delete;
    ~Input(){cleanup();}
    AVFormatContext* context()const noexcept{return context_;}
    int stream(AVMediaType type)const{
        // A deterministic first actual stream, ignoring attached pictures.
        for(unsigned i=0;i<context_->nb_streams;++i){
            const auto* s=context_->streams[i];
            if(s&&s->codecpar&&s->codecpar->codec_type==type&&!(s->disposition&AV_DISPOSITION_ATTACHED_PIC))
                return static_cast<int>(i);
        }
        throw std::runtime_error("Requested AV stream absent");
    }
    const AVCodecParameters& parameters(int index)const{return *context_->streams[index]->codecpar;}
    AVRational time_base(int index)const{return context_->streams[index]->time_base;}
    std::int64_t duration(int index)const{return context_->streams[index]->duration;}
    std::vector<unsigned> audit_packets(){
        std::vector<unsigned> counts(context_->nb_streams);
        auto* packet=av_packet_alloc();if(!packet)throw std::bad_alloc{};
        struct Guard{AVPacket* p;~Guard(){av_packet_free(&p);}} guard{packet};
        for(unsigned reads=0;reads<1000000;++reads){
            const auto status=av_read_frame(context_,packet);
            if(read_failed_)throw std::runtime_error("Inherited AV audit read failed");
            if(status==AVERROR_EOF){
                if(io_->error<0&&io_->error!=AVERROR_EOF)check(io_->error,"AV audit input error");
                return counts;
            }
            check(status,"Read AV audit packet");
            if(packet->stream_index<0||static_cast<unsigned>(packet->stream_index)>=context_->nb_streams||packet->size<0||
                packet->size>64*1024*1024||(packet->flags&AV_PKT_FLAG_CORRUPT))throw std::runtime_error("Corrupt or excessive AV audit packet");
            ++counts[static_cast<std::size_t>(packet->stream_index)];av_packet_unref(packet);
        }
        throw std::runtime_error("AV audit packet budget exhausted");
    }
    template<class Sink>bool decode(int index,Sink&& sink){
        const auto& params=parameters(index);
        const auto* codec=avcodec_find_decoder(params.codec_id);
        if(!codec)throw std::runtime_error("Professional AV decoder absent");
        auto* raw=avcodec_alloc_context3(codec);
        if(!raw)throw std::bad_alloc{};
        struct CodecGuard{AVCodecContext* p;~CodecGuard(){avcodec_free_context(&p);}} guard{raw};
        check(avcodec_parameters_to_context(raw,&params),"Copy AV codec parameters");
        raw->thread_count=1;raw->max_pixels=16ll*1024*1024;
        raw->err_recognition=AV_EF_CRCCHECK|AV_EF_BITSTREAM|AV_EF_BUFFER|AV_EF_EXPLODE;
        raw->pkt_timebase=time_base(index);
        raw->get_format=[](AVCodecContext*,const AVPixelFormat* formats){
            for(auto p=formats;*p!=AV_PIX_FMT_NONE;++p){
                const auto* d=av_pix_fmt_desc_get(*p);
                if(d&&!(d->flags&AV_PIX_FMT_FLAG_HWACCEL))return *p;
            }
            return AV_PIX_FMT_NONE;
        };
        check(avcodec_open2(raw,codec,nullptr),"Open CPU AV codec");
        auto* packet=av_packet_alloc();auto* frame=av_frame_alloc();
        struct Frames{AVPacket* p;AVFrame* f;~Frames(){av_packet_free(&p);av_frame_free(&f);}} frames{packet,frame};
        if(!packet||!frame)throw std::bad_alloc{};
        std::uint64_t output=0;
        const auto drain=[&](bool flushing){
            for(;;){
                const auto status=avcodec_receive_frame(raw,frame);
                if(status==AVERROR_EOF)return 1;
                if(status==AVERROR(EAGAIN)){if(flushing)throw std::runtime_error("Incomplete AV decoder flush");return 0;}
                check(status,"Receive AV frame");
                if((frame->flags&AV_FRAME_FLAG_CORRUPT)||frame->decode_error_flags||++output>1000000)
                    throw std::runtime_error("Corrupt or excessive AV frame");
                const bool more=sink(*frame);av_frame_unref(frame);
                if(!more)return 2;
            }
        };
        for(unsigned reads=0;reads<1000000;++reads){
            const auto status=av_read_frame(context_,packet);
            if(read_failed_)throw std::runtime_error("Inherited AV source read failed");
            if(status==AVERROR_EOF){
                if(io_->error<0&&io_->error!=AVERROR_EOF)check(io_->error,"AV input error");
                check(avcodec_send_packet(raw,nullptr),"Flush AV codec");
                const auto end=drain(true);
                if(end==2)return false;
                if(end!=1||!output)throw std::runtime_error("Incomplete AV decode");
                return true;
            }
            check(status,"Read AV packet");
            if(packet->size<0||packet->size>64*1024*1024||(packet->flags&AV_PKT_FLAG_CORRUPT))
                throw std::runtime_error("Corrupt or excessive AV packet");
            if(packet->stream_index==index){
                check(avcodec_send_packet(raw,packet),"Send AV packet");
                const auto end=drain(false);
                if(end==2)return false;
                if(end==1)throw std::runtime_error("Unexpected AV decoder EOF");
            }
            av_packet_unref(packet);
        }
        throw std::runtime_error("AV packet budget exhausted");
    }
};
inline SourceCodec source_codec(AVCodecID codec) noexcept{
    switch(codec){
    case AV_CODEC_ID_H264:return SourceCodec::h264;
    case AV_CODEC_ID_HEVC:return SourceCodec::hevc;
    case AV_CODEC_ID_VP9:return SourceCodec::vp9;
    case AV_CODEC_ID_AV1:return SourceCodec::av1;
    case AV_CODEC_ID_MPEG1VIDEO:return SourceCodec::mpeg1video;
    case AV_CODEC_ID_MPEG2VIDEO:return SourceCodec::mpeg2video;
    case AV_CODEC_ID_MPEG4:return SourceCodec::mpeg4;
    case AV_CODEC_ID_H263:return SourceCodec::h263;
    case AV_CODEC_ID_VP8:return SourceCodec::vp8;
    case AV_CODEC_ID_THEORA:return SourceCodec::theora;
    case AV_CODEC_ID_WMV1:return SourceCodec::wmv1;
    case AV_CODEC_ID_WMV2:return SourceCodec::wmv2;
    case AV_CODEC_ID_WMV3:return SourceCodec::wmv3;
    case AV_CODEC_ID_VC1:return SourceCodec::vc1;
    case AV_CODEC_ID_FLV1:return SourceCodec::flv1;
    case AV_CODEC_ID_MJPEG:return SourceCodec::mjpeg;
    case AV_CODEC_ID_DVVIDEO:return SourceCodec::dv;
    case AV_CODEC_ID_PRORES:return SourceCodec::prores;
    case AV_CODEC_ID_DNXHD:return SourceCodec::dnxhd;
    case AV_CODEC_ID_FFV1:return SourceCodec::ffv1;
    case AV_CODEC_ID_HUFFYUV:return SourceCodec::huffyuv;
    case AV_CODEC_ID_UTVIDEO:return SourceCodec::utvideo;
    case AV_CODEC_ID_PCM_S8:return SourceCodec::pcm;
    case AV_CODEC_ID_PCM_U8:return SourceCodec::pcm;
    case AV_CODEC_ID_PCM_S16LE:return SourceCodec::pcm;
    case AV_CODEC_ID_PCM_S16BE:return SourceCodec::pcm;
    case AV_CODEC_ID_PCM_S24LE:return SourceCodec::pcm;
    case AV_CODEC_ID_PCM_S24BE:return SourceCodec::pcm;
    case AV_CODEC_ID_PCM_S32LE:return SourceCodec::pcm;
    case AV_CODEC_ID_PCM_S32BE:return SourceCodec::pcm;
    case AV_CODEC_ID_PCM_F32LE:return SourceCodec::float_pcm;
    case AV_CODEC_ID_PCM_F32BE:return SourceCodec::float_pcm;
    case AV_CODEC_ID_PCM_F64LE:return SourceCodec::float_pcm;
    case AV_CODEC_ID_PCM_F64BE:return SourceCodec::float_pcm;
    case AV_CODEC_ID_PCM_ALAW:return SourceCodec::alaw;
    case AV_CODEC_ID_PCM_MULAW:return SourceCodec::mulaw;
    case AV_CODEC_ID_ALAC:return SourceCodec::alac;
    case AV_CODEC_ID_FLAC:return SourceCodec::flac;
    case AV_CODEC_ID_VORBIS:return SourceCodec::vorbis;
    case AV_CODEC_ID_OPUS:return SourceCodec::opus;
    case AV_CODEC_ID_AAC:return SourceCodec::aac;
    case AV_CODEC_ID_MP3:return SourceCodec::mp3;
    case AV_CODEC_ID_MP2:return SourceCodec::mp2;
    case AV_CODEC_ID_AC3:return SourceCodec::ac3;
    case AV_CODEC_ID_EAC3:return SourceCodec::eac3;
    case AV_CODEC_ID_DTS:return SourceCodec::dts;
    case AV_CODEC_ID_WMAV1:return SourceCodec::wmav1;
    case AV_CODEC_ID_WMAV2:return SourceCodec::wmav2;
    case AV_CODEC_ID_WMAPRO:return SourceCodec::wmapro;
    case AV_CODEC_ID_WMALOSSLESS:return SourceCodec::wmalossless;
    case AV_CODEC_ID_APE:return SourceCodec::ape;
    case AV_CODEC_ID_WAVPACK:return SourceCodec::wavpack;
    case AV_CODEC_ID_TTA:return SourceCodec::tta;
    default:return SourceCodec::unknown;
    }
}
inline unsigned source_depth(const AVCodecParameters& p) noexcept{
    const auto c=source_codec(p.codec_id);
    if(c!=SourceCodec::pcm&&c!=SourceCodec::float_pcm&&c!=SourceCodec::flac&&c!=SourceCodec::alac&&c!=SourceCodec::ape&&c!=SourceCodec::wavpack&&c!=SourceCodec::tta&&c!=SourceCodec::wmalossless)return 0;
    const auto bits=p.bits_per_raw_sample>0?p.bits_per_raw_sample:((c==SourceCodec::pcm||c==SourceCodec::float_pcm)?av_get_bits_per_sample(p.codec_id):0);
    return bits>0&&bits<=64?static_cast<unsigned>(bits):0;
}
inline SourceTagPresence source_tags(const AVFormatContext* context,int index) noexcept{
    if(!context||index<0||static_cast<unsigned>(index)>=context->nb_streams||!context->streams[index])return SourceTagPresence::unknown;
    return av_dict_count(context->metadata)>0||av_dict_count(context->streams[index]->metadata)>0?SourceTagPresence::present:SourceTagPresence::absent;
}
inline SourceTransfer source_transfer(AVColorTransferCharacteristic transfer) noexcept{
    switch(transfer){
    case AVCOL_TRC_UNSPECIFIED:return SourceTransfer::unknown;
    case AVCOL_TRC_SMPTE2084:return SourceTransfer::pq;
    case AVCOL_TRC_ARIB_STD_B67:return SourceTransfer::hlg;
    case AVCOL_TRC_LINEAR:return SourceTransfer::linear;
    case AVCOL_TRC_BT709:case AVCOL_TRC_GAMMA22:case AVCOL_TRC_GAMMA28:case AVCOL_TRC_SMPTE170M:
    case AVCOL_TRC_SMPTE240M:case AVCOL_TRC_IEC61966_2_1:case AVCOL_TRC_BT2020_10:case AVCOL_TRC_BT2020_12:return SourceTransfer::sdr;
    default:return SourceTransfer::other;
    }
}
inline bool audio_codec(AVCodecID codec) noexcept{
    switch(codec){
    case AV_CODEC_ID_PCM_S8:case AV_CODEC_ID_PCM_U8:
    case AV_CODEC_ID_PCM_S16LE:case AV_CODEC_ID_PCM_S16BE:
    case AV_CODEC_ID_PCM_S24LE:case AV_CODEC_ID_PCM_S24BE:
    case AV_CODEC_ID_PCM_S32LE:case AV_CODEC_ID_PCM_S32BE:
    case AV_CODEC_ID_PCM_F32LE:case AV_CODEC_ID_PCM_F32BE:
    case AV_CODEC_ID_PCM_F64LE:case AV_CODEC_ID_PCM_F64BE:
    case AV_CODEC_ID_PCM_ALAW:case AV_CODEC_ID_PCM_MULAW:
    case AV_CODEC_ID_ALAC:case AV_CODEC_ID_FLAC:case AV_CODEC_ID_VORBIS:case AV_CODEC_ID_OPUS:
    case AV_CODEC_ID_AAC:case AV_CODEC_ID_MP3:case AV_CODEC_ID_MP2:
    case AV_CODEC_ID_AC3:case AV_CODEC_ID_EAC3:case AV_CODEC_ID_DTS:
    case AV_CODEC_ID_WMAV1:case AV_CODEC_ID_WMAV2:case AV_CODEC_ID_WMAPRO:case AV_CODEC_ID_WMALOSSLESS:
    case AV_CODEC_ID_APE:case AV_CODEC_ID_WAVPACK:case AV_CODEC_ID_TTA:return true;
    default:return false;
    }
}
inline bool video_codec(AVCodecID codec) noexcept{
    switch(codec){
    case AV_CODEC_ID_H264:case AV_CODEC_ID_HEVC:case AV_CODEC_ID_VP9:case AV_CODEC_ID_AV1:
    case AV_CODEC_ID_MPEG1VIDEO:case AV_CODEC_ID_MPEG2VIDEO:case AV_CODEC_ID_MPEG4:
    case AV_CODEC_ID_H263:case AV_CODEC_ID_VP8:case AV_CODEC_ID_THEORA:
    case AV_CODEC_ID_WMV1:case AV_CODEC_ID_WMV2:case AV_CODEC_ID_WMV3:case AV_CODEC_ID_VC1:
    case AV_CODEC_ID_FLV1:case AV_CODEC_ID_MJPEG:case AV_CODEC_ID_DVVIDEO:
    case AV_CODEC_ID_PRORES:case AV_CODEC_ID_DNXHD:case AV_CODEC_ID_FFV1:
    case AV_CODEC_ID_HUFFYUV:case AV_CODEC_ID_UTVIDEO:return true;
    default:return false;
    }
}
inline bool existing_mf_video(AVCodecID codec) noexcept{
    return codec==AV_CODEC_ID_H264||codec==AV_CODEC_ID_HEVC||codec==AV_CODEC_ID_VP9||codec==AV_CODEC_ID_AV1;
}
}
