#include "extended_image.hpp"
#include "extended_input.hpp"
extern "C" {
#include <libswscale/swscale.h>
#include <libavutil/pixdesc.h>
}
#include <cstring>
#include <vector>
namespace media_worker {
namespace {
struct Memory {
    std::span<const std::byte> bytes;
    std::size_t at{};
    static int read(void* opaque,std::uint8_t* out,int requested){
        auto& self=*static_cast<Memory*>(opaque);
        if(requested<=0)return AVERROR(EINVAL);
        const auto count=std::min(self.bytes.size()-self.at,static_cast<std::size_t>(requested));
        if(!count)return AVERROR_EOF;
        std::memcpy(out,self.bytes.data()+self.at,count);self.at+=count;
        return static_cast<int>(count);
    }
    static std::int64_t seek(void* opaque,std::int64_t offset,int mode){
        auto& self=*static_cast<Memory*>(opaque);
        if(mode&AVSEEK_SIZE)return static_cast<std::int64_t>(self.bytes.size());
        mode&=~AVSEEK_FORCE;
        const auto size=static_cast<std::int64_t>(self.bytes.size());
        const auto base=mode==SEEK_SET?0ll:mode==SEEK_CUR?static_cast<std::int64_t>(self.at):mode==SEEK_END?size:-1ll;
        if(base<0||offset< -base||offset>size-base)return AVERROR(EINVAL);
        self.at=static_cast<std::size_t>(base+offset);return static_cast<std::int64_t>(self.at);
    }
};
struct Scaler{SwsContext* value{};~Scaler(){sws_freeContext(value);}};
}
void decode_extended_image(std::span<const std::byte> input,const ExtendedRasterSink& sink){
    if(input.empty()||input.size()>media::bmp_ipc_limit||!sink)
        throw std::invalid_argument("Extended image buffer exceeds budget");
    Memory memory{input};
    AvInput source;
    // Restrict still-image demuxers. No video-as-image, SVG external resources,
    // generic playlists, or arbitrary image sequences.
    const std::string_view signature(reinterpret_cast<const char*>(input.data()),input.size());
    const auto starts=[&](std::string_view magic){return signature.starts_with(magic);};
    const char* demuxer=nullptr;
    AVCodecID expected=AV_CODEC_ID_NONE;
    const bool ico=starts(std::string_view("\0\0\1\0",4));
    if(ico){
        // ICO directories can describe multiple distinct images. Never silently choose one.
        if(signature.size()<6||static_cast<unsigned char>(signature[4])!=1||signature[5]!=0)
            throw std::runtime_error("ICO requires exactly one complete directory entry");
        demuxer="ico";
    }else if(starts(std::string_view("\x00\x00\x00\x0c" "jP  \r\n\x87\n",12))||
             starts(std::string_view("\xff\x4f\xff\x51",4))){
        demuxer="j2k_pipe";expected=AV_CODEC_ID_JPEG2000;
    }else if(signature.size()>=3&&signature[0]=='P'&&
        (signature[2]==' '||signature[2]=='\t'||signature[2]=='\r'||signature[2]=='\n'||
         signature[2]=='\v'||signature[2]=='\f')){
        switch(signature[1]){
            case '1':case '4':demuxer="pbm_pipe";expected=AV_CODEC_ID_PBM;break;
            case '2':case '5':demuxer="pgm_pipe";expected=AV_CODEC_ID_PGM;break;
            case '3':case '6':demuxer="ppm_pipe";expected=AV_CODEC_ID_PPM;break;
            case '7':demuxer="pam_pipe";expected=AV_CODEC_ID_PAM;break;
            default:break;
        }
    }
    // Strong header signatures take precedence over a coincidental TGA footer.
    const bool targa=!demuxer&&signature.size()>=44&&
        signature.substr(signature.size()-18)==std::string_view("TRUEVISION-XFILE.\0",18);
    if(!demuxer&&!targa)throw std::runtime_error("Unsupported extended still signature");
    AvDecoder decoder;
    unsigned width{},height{};
    std::vector<std::byte> result;
    const auto consume=[&](const AVFrame& frame){
        if(!result.empty())throw std::runtime_error("Multi-frame image requires frame-aware analysis");
        if(frame.width<=0||frame.height<=0||frame.width>8192||frame.height>8192)
            throw std::runtime_error("Image dimensions exceed policy");
        const auto* desc=av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
        if(!desc||(desc->flags&(AV_PIX_FMT_FLAG_HWACCEL|AV_PIX_FMT_FLAG_FLOAT))||
            frame.color_trc==AVCOL_TRC_SMPTE2084||frame.color_trc==AVCOL_TRC_ARIB_STD_B67)
            throw std::runtime_error("Extended still requires separately qualified floating/HDR path");
        for(unsigned c=0;c<desc->nb_components;++c)if(desc->comp[c].depth>16)
            throw std::runtime_error("Extended still depth exceeds RGBA16 domain");
        const auto bytes=static_cast<std::size_t>(frame.width)*static_cast<std::size_t>(frame.height)*8;
        if(bytes>128ull*1024*1024)throw std::runtime_error("Image output exceeds policy");
        Scaler scaler{sws_getContext(frame.width,frame.height,static_cast<AVPixelFormat>(frame.format),
            frame.width,frame.height,AV_PIX_FMT_RGBA64LE,SWS_BICUBIC,nullptr,nullptr,nullptr)};
        if(!scaler.value)throw std::runtime_error("RGBA16 conversion unavailable");
        // swscale may write SIMD padding; use aligned FFmpeg-owned output
        // rather than writing directly into an exact-size authenticated map.
        AVFrame* converted=av_frame_alloc();
        if(!converted)throw std::bad_alloc();
        struct FrameGuard{AVFrame* value;~FrameGuard(){av_frame_free(&value);}} guard{converted};
        converted->format=AV_PIX_FMT_RGBA64LE;converted->width=frame.width;converted->height=frame.height;
        avcheck(av_frame_get_buffer(converted,32),"Allocate RGB conversion buffer");
        if(sws_scale(scaler.value,frame.data,frame.linesize,0,frame.height,converted->data,converted->linesize)!=frame.height)
            throw std::runtime_error("Incomplete image conversion");
        const auto row=static_cast<std::size_t>(frame.width)*8;
        result.resize(bytes);
        for(int y=0;y<frame.height;++y)
            std::memcpy(result.data()+static_cast<std::size_t>(y)*row,converted->data[0]+static_cast<std::size_t>(y)*static_cast<std::size_t>(converted->linesize[0]),row);
        width=static_cast<unsigned>(frame.width);height=static_cast<unsigned>(frame.height);
    };
    if(targa){
        // TGA 2.0 has a content signature but no standalone FFmpeg demuxer.
        // Pass exactly one bounded packet to the explicit software decoder.
        AVCodecParameters* parameters=avcodec_parameters_alloc();
        if(!parameters)throw std::bad_alloc();
        struct Parameters{AVCodecParameters* value;~Parameters(){avcodec_parameters_free(&value);}} guard{parameters};
        parameters->codec_type=AVMEDIA_TYPE_VIDEO;parameters->codec_id=AV_CODEC_ID_TARGA;
        decoder.open(parameters);
        avcheck(av_new_packet(decoder.packet,static_cast<int>(input.size())),"Allocate TGA packet");
        std::memcpy(decoder.packet->data,input.data(),input.size());
        avcheck(avcodec_send_packet(decoder.codec,decoder.packet),"Submit TGA packet");
        for(;;){
            const auto status=avcodec_receive_frame(decoder.codec,decoder.frame);
            if(status==AVERROR(EAGAIN)||status==AVERROR_EOF)break;
            avcheck(status,"Decode TGA");
            if(decoder.frame->flags&AV_FRAME_FLAG_CORRUPT)throw std::runtime_error("Corrupt TGA image");
            consume(*decoder.frame);av_frame_unref(decoder.frame);
        }
        avcheck(avcodec_send_packet(decoder.codec,nullptr),"Flush TGA decoder");
        for(;;){
            const auto status=avcodec_receive_frame(decoder.codec,decoder.frame);
            if(status==AVERROR_EOF)break;
            avcheck(status,"Flush TGA frame");
            consume(*decoder.frame);av_frame_unref(decoder.frame);
        }
    }else{
        source.open(&memory,Memory::read,Memory::seek,demuxer,demuxer);
        const int stream=select_stream(*source.format,AVMEDIA_TYPE_VIDEO);
        if(source.format->nb_streams!=1)throw std::runtime_error("Extended still requires one image stream");
        const auto* parameters=source.format->streams[stream]->codecpar;
        if(ico?(parameters->codec_id!=AV_CODEC_ID_PNG&&parameters->codec_id!=AV_CODEC_ID_BMP):
               parameters->codec_id!=expected)
            throw std::runtime_error("Extended still demuxer and codec disagree");
        decoder.open(parameters);
        decoder.decode(source.format,stream,consume);
    }
    if(result.empty())throw std::runtime_error("No complete image frame");
    sink(width,height,result);
}
}
