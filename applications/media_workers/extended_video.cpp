#include "extended_video.hpp"
#include "extended_stream.hpp"
extern "C" {
#include <libavutil/pixdesc.h>
#include <libavutil/mathematics.h>
#include <libswscale/swscale.h>
}
#include <optional>
namespace media_worker {
namespace {
struct Scaler {SwsContext* value{};~Scaler(){sws_freeContext(value);}};
struct Frame {AVFrame* value=av_frame_alloc();~Frame(){av_frame_free(&value);}};
int matrix(const AVFrame& frame){
    switch(frame.colorspace){
        case AVCOL_SPC_UNSPECIFIED:return frame.height<=576?SWS_CS_ITU601:SWS_CS_ITU709;
        case AVCOL_SPC_BT709:return SWS_CS_ITU709;
        case AVCOL_SPC_FCC:return SWS_CS_FCC;
        case AVCOL_SPC_BT470BG:case AVCOL_SPC_SMPTE170M:return SWS_CS_ITU601;
        case AVCOL_SPC_SMPTE240M:return SWS_CS_SMPTE240M;
        default:throw std::runtime_error("Extended video color matrix is not qualified");
    }
}
void validate_color(const AVFrame& frame,const AVPixFmtDescriptor& pixel){
    if(pixel.flags&(AV_PIX_FMT_FLAG_HWACCEL|AV_PIX_FMT_FLAG_BITSTREAM|AV_PIX_FMT_FLAG_BAYER))
        throw std::runtime_error("Unsupported software video pixel layout");
    for(unsigned c=0;c<pixel.nb_components;++c)
        if(pixel.comp[c].depth>8)throw std::runtime_error("Extended high-bit-depth video requires native precision path");
    switch(frame.color_trc){
        case AVCOL_TRC_UNSPECIFIED:case AVCOL_TRC_BT709:case AVCOL_TRC_GAMMA22:case AVCOL_TRC_GAMMA28:
        case AVCOL_TRC_SMPTE170M:case AVCOL_TRC_SMPTE240M:case AVCOL_TRC_IEC61966_2_1:break;
        default:throw std::runtime_error("Extended video transfer function is not qualified");
    }
    switch(frame.color_primaries){
        case AVCOL_PRI_UNSPECIFIED:case AVCOL_PRI_BT709:case AVCOL_PRI_BT470BG:case AVCOL_PRI_SMPTE170M:case AVCOL_PRI_SMPTE240M:break;
        default:throw std::runtime_error("Extended video primaries are not qualified");
    }
}
}
void visit_extended_video(const std::shared_ptr<FileSource>& source,
    const std::function<bool(std::int64_t,const media::VideoGeometry&)>& select,
    const std::function<void(const media::VideoRgbSurface&,const media::VideoGeometry&)>& emit){
    ExtendedStream input;input.value.Attach(new VideoStream(source));input.length=source->length;
    AvInput format;
    format.open(&input,ExtendedStream::read,ExtendedStream::seek,
        "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,asf,mpeg,mpegts,flv,ogg,rm");
    const int stream=select_stream(*format.format,AVMEDIA_TYPE_VIDEO);
    const auto* track=format.format->streams[stream];
    const auto* parameters=track->codecpar;
    switch(parameters->codec_id){
        case AV_CODEC_ID_H264:case AV_CODEC_ID_HEVC:case AV_CODEC_ID_AV1:
        case AV_CODEC_ID_VP8:case AV_CODEC_ID_VP9:case AV_CODEC_ID_MPEG1VIDEO:case AV_CODEC_ID_MPEG2VIDEO:
        case AV_CODEC_ID_MPEG4:case AV_CODEC_ID_MSMPEG4V2:case AV_CODEC_ID_MSMPEG4V3:
        case AV_CODEC_ID_WMV1:case AV_CODEC_ID_WMV2:case AV_CODEC_ID_WMV3:case AV_CODEC_ID_VC1:
        case AV_CODEC_ID_FLV1:case AV_CODEC_ID_H263:case AV_CODEC_ID_THEORA:
        case AV_CODEC_ID_RV30:case AV_CODEC_ID_RV40:case AV_CODEC_ID_MJPEG:
        case AV_CODEC_ID_RAWVIDEO:case AV_CODEC_ID_HUFFYUV:case AV_CODEC_ID_FFV1:break;
        default:throw std::runtime_error("Extended software video codec is not qualified");
    }
    if(track->time_base.num<=0||track->time_base.den<=0)throw std::runtime_error("Invalid video time base");
    AvDecoder decoder;decoder.open(parameters);
    std::optional<std::int64_t> origin;
    std::int64_t previous=-1;
    Scaler scaler;Frame converted;
    if(!converted.value)throw std::bad_alloc();
    decoder.decode(format.format,stream,[&](const AVFrame& frame){
        if(frame.width<=0||frame.height<=0||frame.crop_top||frame.crop_bottom||frame.crop_left||frame.crop_right)
            throw std::runtime_error("Unqualified extended video geometry or crop");
        const auto geometry=media::video_geometry(static_cast<unsigned>(frame.width),static_cast<unsigned>(frame.height));
        const auto* pixel=av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
        if(!pixel)throw std::runtime_error("Unknown video pixel format");
        validate_color(frame,*pixel);
        if(frame.best_effort_timestamp==AV_NOPTS_VALUE)throw std::runtime_error("Missing video timestamp");
        const auto timestamp=av_rescale_q(frame.best_effort_timestamp,track->time_base,AVRational{1,10000000});
        if(timestamp==std::numeric_limits<std::int64_t>::min()||timestamp==std::numeric_limits<std::int64_t>::max())
            throw std::runtime_error("Video timestamp overflow");
        if(!origin)origin=timestamp;
        if(timestamp<*origin||(*origin<0&&timestamp>std::numeric_limits<std::int64_t>::max()+*origin))
            throw std::runtime_error("Invalid video timestamp origin");
        const auto elapsed=timestamp-*origin;
        if(elapsed<previous)throw std::runtime_error("Nonmonotonic video timestamp");
        previous=elapsed;
        if(!select(elapsed,geometry))return;
        scaler.value=sws_getCachedContext(scaler.value,frame.width,frame.height,static_cast<AVPixelFormat>(frame.format),
            frame.width,frame.height,AV_PIX_FMT_BGRA,SWS_BICUBIC,nullptr,nullptr,nullptr);
        if(!scaler.value)throw std::runtime_error("Video RGB conversion unavailable");
        if(!(pixel->flags&AV_PIX_FMT_FLAG_RGB)){
            const auto* coefficients=sws_getCoefficients(matrix(frame));
            const int full=frame.color_range==AVCOL_RANGE_JPEG?1:0;
            avcheck(sws_setColorspaceDetails(scaler.value,coefficients,full,coefficients,1,0,1<<16,1<<16),"Set SDR conversion");
        }
        if(converted.value->width!=frame.width||converted.value->height!=frame.height){
            av_frame_unref(converted.value);
            converted.value->format=AV_PIX_FMT_BGRA;converted.value->width=frame.width;converted.value->height=frame.height;
            avcheck(av_frame_get_buffer(converted.value,32),"Allocate video RGB surface");
        }
        avcheck(av_frame_make_writable(converted.value),"Make video surface writable");
        if(sws_scale(scaler.value,frame.data,frame.linesize,0,frame.height,converted.value->data,converted.value->linesize)!=frame.height)
            throw std::runtime_error("Incomplete video RGB conversion");
        const auto pitch=converted.value->linesize[0];
        if(pitch<=0)throw std::runtime_error("Invalid RGB surface pitch");
        const auto extent=static_cast<std::size_t>(pitch)*static_cast<std::size_t>(frame.height);
        if(!converted.value->buf[0]||extent>converted.value->buf[0]->size)
            throw std::runtime_error("Invalid RGB surface allocation");
        emit(media::VideoRgbSurface({reinterpret_cast<const std::byte*>(converted.value->data[0]),extent},0,pitch,
            geometry.width,geometry.height),geometry);
    });
    if(!origin)throw std::runtime_error("No decoded video frame");
}
}
