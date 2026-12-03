#include "extended_image.hpp"
#include "extended_input.hpp"
extern "C" {
#include <libswscale/swscale.h>
}
#include <cstring>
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
media::DecodedDimensions decode_extended_image(std::span<const std::byte> input,std::span<std::byte> output){
    if(input.empty()||input.size()>media::bmp_ipc_limit||output.empty()||output.size()>media::bmp_ipc_limit)
        throw std::invalid_argument("Extended image buffer exceeds budget");
    Memory memory{input};
    AvInput source;
    // Restrict still-image demuxers. No video-as-image, SVG external resources,
    // generic playlists, or arbitrary image sequences.
    constexpr auto allowed="bmp_pipe,jpeg_pipe,png_pipe,webp_pipe,tiff_pipe,j2k_pipe,jpegxl_pipe,psd_pipe,exr_pipe,hdr_pipe,pbm_pipe,pgm_pipe,pgmyuv_pipe,ppm_pipe,pam_pipe,pfm_pipe,phm_pipe,ico,gif,apng,mov,mp4,m4a,3gp,3g2,mj2";
    const std::string_view signature(reinterpret_cast<const char*>(input.data()),input.size());
    const bool iso=signature.size()>=12&&signature.substr(4,4)=="ftyp"&&
        (signature.substr(8,4)=="avif"||signature.substr(8,4)=="heic"||signature.substr(8,4)=="mif1");
    // ISO BMFF is allowed only for recognized image brands.
    const auto formats=iso?allowed:"bmp_pipe,jpeg_pipe,png_pipe,webp_pipe,tiff_pipe,j2k_pipe,jpegxl_pipe,psd_pipe,exr_pipe,hdr_pipe,pbm_pipe,pgm_pipe,pgmyuv_pipe,ppm_pipe,pam_pipe,pfm_pipe,phm_pipe,ico,gif,apng";
    const bool targa=signature.size()>=44&&signature.substr(signature.size()-18)==std::string_view("TRUEVISION-XFILE.\0",18);
    AvDecoder decoder;
    media::DecodedDimensions result{};
    const auto consume=[&](const AVFrame& frame){
        if(result.bytes)throw std::runtime_error("Multi-frame image requires frame-aware analysis");
        if(frame.width<=0||frame.height<=0||frame.width>8192||frame.height>8192)
            throw std::runtime_error("Image dimensions exceed policy");
        const auto bytes=static_cast<std::size_t>(frame.width)*static_cast<std::size_t>(frame.height)*3;
        if(bytes>output.size())throw std::runtime_error("Image output exceeds policy");
        Scaler scaler{sws_getContext(frame.width,frame.height,static_cast<AVPixelFormat>(frame.format),
            frame.width,frame.height,AV_PIX_FMT_RGB24,SWS_BICUBIC,nullptr,nullptr,nullptr)};
        if(!scaler.value)throw std::runtime_error("RGB8 conversion unavailable");
        // swscale may write SIMD padding; use aligned FFmpeg-owned output
        // rather than writing directly into an exact-size authenticated map.
        AVFrame* converted=av_frame_alloc();
        if(!converted)throw std::bad_alloc();
        struct FrameGuard{AVFrame* value;~FrameGuard(){av_frame_free(&value);}} guard{converted};
        converted->format=AV_PIX_FMT_RGB24;converted->width=frame.width;converted->height=frame.height;
        avcheck(av_frame_get_buffer(converted,32),"Allocate RGB conversion buffer");
        if(sws_scale(scaler.value,frame.data,frame.linesize,0,frame.height,converted->data,converted->linesize)!=frame.height)
            throw std::runtime_error("Incomplete image conversion");
        const auto row=static_cast<std::size_t>(frame.width)*3;
        for(int y=0;y<frame.height;++y)
            std::memcpy(output.data()+static_cast<std::size_t>(y)*row,converted->data[0]+static_cast<std::size_t>(y)*static_cast<std::size_t>(converted->linesize[0]),row);
        result={static_cast<std::uint32_t>(frame.width),static_cast<std::uint32_t>(frame.height),bytes};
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
        source.open(&memory,Memory::read,Memory::seek,formats);
        const int stream=select_stream(*source.format,AVMEDIA_TYPE_VIDEO);
        const auto* parameters=source.format->streams[stream]->codecpar;
        switch(parameters->codec_id){
            case AV_CODEC_ID_BMP:case AV_CODEC_ID_MJPEG:case AV_CODEC_ID_PNG:case AV_CODEC_ID_WEBP:
            case AV_CODEC_ID_TIFF:case AV_CODEC_ID_JPEG2000:case AV_CODEC_ID_JPEGXL:case AV_CODEC_ID_PSD:
            case AV_CODEC_ID_EXR:case AV_CODEC_ID_PBM:case AV_CODEC_ID_PGM:case AV_CODEC_ID_PGMYUV:
            case AV_CODEC_ID_PPM:case AV_CODEC_ID_PAM:case AV_CODEC_ID_PFM:case AV_CODEC_ID_PHM:
            case AV_CODEC_ID_GIF:case AV_CODEC_ID_APNG:break;
            case AV_CODEC_ID_AV1:case AV_CODEC_ID_HEVC:
                if(!iso)throw std::runtime_error("Video codec requires recognized still-image container");
                break;
            default:{
                const std::string_view name=avcodec_get_name(parameters->codec_id);
                if(name!="hdr"&&name!="radiance_hdr")throw std::runtime_error("Unsupported still-image codec");
                break;
            }
        }
        decoder.open(parameters);
        decoder.decode(source.format,stream,consume);
    }
    if(!result.bytes)throw std::runtime_error("No complete image frame");
    return result;
}
}
