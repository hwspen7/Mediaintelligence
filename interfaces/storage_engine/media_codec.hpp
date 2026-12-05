#pragma once
#include <cstdint>
#include <string_view>
namespace media {
// Stable wire IDs, independent of the FFmpeg ABI and Media Foundation GUIDs.
enum class SourceCodec:std::uint32_t {unknown=0,h264,hevc,vp9,av1,mpeg1video,mpeg2video,mpeg4,h263,vp8,theora,wmv1,wmv2,wmv3,vc1,flv1,mjpeg,dv,prores,dnxhd,ffv1,huffyuv,utvideo,pcm=100,float_pcm,alaw,mulaw,alac,flac,vorbis,opus,aac,mp3,mp2,ac3,eac3,dts,wmav1,wmav2,wmapro,wmalossless,ape,wavpack,tta};
enum class SourceTagPresence:std::uint32_t {unknown=0,present=1,absent=2};
enum class SourceTransfer:std::uint32_t {unknown=0,sdr=1,pq=2,hlg=3,linear=4,other=5};
constexpr bool video_codec_id(SourceCodec c){const auto n=static_cast<std::uint32_t>(c);return !n||(n>=1&&n<=22);}
constexpr bool audio_codec_id(SourceCodec c){const auto n=static_cast<std::uint32_t>(c);return !n||(n>=100&&n<=120);}
constexpr bool tag_presence_valid(SourceTagPresence p){return static_cast<std::uint32_t>(p)<=2;}
constexpr bool source_transfer_valid(SourceTransfer p){return static_cast<std::uint32_t>(p)<=5;}
constexpr std::string_view source_codec_name(SourceCodec c){
    switch(c){
    case SourceCodec::h264:return "H.264";
    case SourceCodec::hevc:return "HEVC";
    case SourceCodec::vp9:return "VP9";
    case SourceCodec::av1:return "AV1";
    case SourceCodec::mpeg1video:return "MPEG-1 Video";
    case SourceCodec::mpeg2video:return "MPEG-2 Video";
    case SourceCodec::mpeg4:return "MPEG-4 Visual";
    case SourceCodec::h263:return "H.263";
    case SourceCodec::vp8:return "VP8";
    case SourceCodec::theora:return "Theora";
    case SourceCodec::wmv1:return "WMV1";
    case SourceCodec::wmv2:return "WMV2";
    case SourceCodec::wmv3:return "WMV3";
    case SourceCodec::vc1:return "VC-1";
    case SourceCodec::flv1:return "FLV1";
    case SourceCodec::mjpeg:return "Motion JPEG";
    case SourceCodec::dv:return "DV";
    case SourceCodec::prores:return "ProRes";
    case SourceCodec::dnxhd:return "DNxHD / DNxHR";
    case SourceCodec::ffv1:return "FFV1";
    case SourceCodec::huffyuv:return "HuffYUV";
    case SourceCodec::utvideo:return "Ut Video";
    case SourceCodec::pcm:return "PCM";
    case SourceCodec::float_pcm:return "IEEE float PCM";
    case SourceCodec::alaw:return "A-law";
    case SourceCodec::mulaw:return "mu-law";
    case SourceCodec::alac:return "ALAC";
    case SourceCodec::flac:return "FLAC";
    case SourceCodec::vorbis:return "Vorbis";
    case SourceCodec::opus:return "Opus";
    case SourceCodec::aac:return "AAC";
    case SourceCodec::mp3:return "MP3";
    case SourceCodec::mp2:return "MP2";
    case SourceCodec::ac3:return "AC-3";
    case SourceCodec::eac3:return "E-AC-3";
    case SourceCodec::dts:return "DTS";
    case SourceCodec::wmav1:return "WMA1";
    case SourceCodec::wmav2:return "WMA2";
    case SourceCodec::wmapro:return "WMA Pro";
    case SourceCodec::wmalossless:return "WMA Lossless";
    case SourceCodec::ape:return "Monkey's Audio";
    case SourceCodec::wavpack:return "WavPack";
    case SourceCodec::tta:return "TTA";
    default:return "";
    }
}
}
