#pragma once
// FFmpeg input is restricted to caller-owned bytes or an inherited read-only
// stream. No file paths, URLs, network, playlists or external resource opens.
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
}
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <limits>
#include <new>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
namespace media_worker {
inline void avcheck(int result,const char* action){
    if(result<0){
        char description[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(result,description,sizeof(description));
        throw std::runtime_error(std::string(action)+": "+description);
    }
}
struct AvInput {
    AVIOContext* io{};
    AVFormatContext* format{};
    AvInput()=default;
    AvInput(const AvInput&)=delete;
    AvInput& operator=(const AvInput&)=delete;
    ~AvInput(){if(format)avformat_close_input(&format);if(io){av_freep(&io->buffer);avio_context_free(&io);}}
    static int deny_open(AVFormatContext*,AVIOContext**,const char*,int,AVDictionary**){return AVERROR(EACCES);}
    void open(void* opaque,int(*read)(void*,std::uint8_t*,int),
        std::int64_t(*seek)(void*,std::int64_t,int),const char* formats,const char* forced=nullptr){
        constexpr int buffer_size=32768;
        auto* buffer=static_cast<unsigned char*>(av_malloc(buffer_size));
        if(!buffer)throw std::bad_alloc();
        io=avio_alloc_context(buffer,buffer_size,0,opaque,read,nullptr,seek);
        if(!io){av_free(buffer);throw std::bad_alloc();}
        format=avformat_alloc_context();
        if(!format)throw std::bad_alloc();
        format->pb=io;format->flags|=AVFMT_FLAG_CUSTOM_IO;
        format->io_open=deny_open;
        format->max_streams=64;
        format->probesize=1024*1024;
        format->max_analyze_duration=5*AV_TIME_BASE;
        struct Dictionary{AVDictionary* value{};~Dictionary(){av_dict_free(&value);}} options;
        avcheck(av_dict_set(&options.value,"format_whitelist",formats,0),"Set demuxer allowlist");
        avcheck(av_dict_set(&options.value,"protocol_whitelist","pipe",0),"Set protocol allowlist");
        const AVInputFormat* demuxer=forced?av_find_input_format(forced):nullptr;
        if(forced&&!demuxer)throw std::runtime_error("Configured demuxer unavailable");
        avcheck(avformat_open_input(&format,nullptr,demuxer,&options.value),"Open bounded media stream");
        avcheck(avformat_find_stream_info(format,nullptr),"Read media stream information");
    }
};
struct AvDecoder {
    AVCodecContext* codec{};
    AVPacket* packet=av_packet_alloc();
    AVFrame* frame=av_frame_alloc();
    AvDecoder()=default;
    AvDecoder(const AvDecoder&)=delete;
    AvDecoder& operator=(const AvDecoder&)=delete;
    ~AvDecoder(){av_frame_free(&frame);av_packet_free(&packet);avcodec_free_context(&codec);}
    void open(const AVCodecParameters* parameters){
        if(!packet||!frame)throw std::bad_alloc();
        const auto* decoder=avcodec_find_decoder(parameters->codec_id);
        if(!decoder||(decoder->capabilities&AV_CODEC_CAP_HARDWARE))throw std::runtime_error("Software codec unavailable");
        codec=avcodec_alloc_context3(decoder);
        if(!codec)throw std::bad_alloc();
        avcheck(avcodec_parameters_to_context(codec,parameters),"Set decoder parameters");
        codec->thread_count=1;
        codec->max_pixels=8192ll*8192;
        codec->err_recognition=AV_EF_EXPLODE|AV_EF_CAREFUL;
        avcheck(avcodec_open2(codec,decoder,nullptr),"Open software codec");
    }
    template<class Consume>void decode(AVFormatContext* format,int stream,Consume consume){
        const auto drain=[&](){
            for(;;){
                const int result=avcodec_receive_frame(codec,frame);
                if(result==AVERROR(EAGAIN)||result==AVERROR_EOF)return result;
                avcheck(result,"Decode media frame");
                if(frame->flags&AV_FRAME_FLAG_CORRUPT)throw std::runtime_error("Corrupt decoded frame");
                consume(*frame);av_frame_unref(frame);
            }
        };
        for(unsigned packets=0;packets<1000000;++packets){
            const int result=av_read_frame(format,packet);
            if(result==AVERROR_EOF){
                if(format->pb->error<0&&format->pb->error!=AVERROR_EOF)avcheck(format->pb->error,"Read media");
                avcheck(avcodec_send_packet(codec,nullptr),"Flush decoder");
                if(drain()!=AVERROR_EOF)throw std::runtime_error("Incomplete decoder flush");
                return;
            }
            avcheck(result,"Read media packet");
            if(packet->size<0||packet->size>32*1024*1024)throw std::runtime_error("Media packet exceeds budget");
            if(packet->stream_index==stream){
                if(packet->flags&AV_PKT_FLAG_CORRUPT)throw std::runtime_error("Corrupt media packet");
                avcheck(avcodec_send_packet(codec,packet),"Submit media packet");
                static_cast<void>(drain());
            }
            av_packet_unref(packet);
        }
        throw std::runtime_error("Media packet count exceeds budget");
    }
};
inline int select_stream(const AVFormatContext& format,AVMediaType type){
    for(unsigned i=0;i<format.nb_streams;++i)
        if(format.streams[i]->codecpar->codec_type==type&&
           !(format.streams[i]->disposition&AV_DISPOSITION_ATTACHED_PIC))return static_cast<int>(i);
    throw std::runtime_error(type==AVMEDIA_TYPE_AUDIO?"No audio track detected":"No image stream detected");
}
}
