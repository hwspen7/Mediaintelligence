#pragma once
#include <array>
#include <cstddef>
#include <string_view>
namespace media {
enum class FormatFamily { image, video, audio, unknown };
enum class FormatRoute { native, system_codec, extended_codec, specialized, unqualified };
enum class Rgb8Capability { none, builtin, professional };
struct FormatEntry {
    std::u8string_view extension;
    FormatFamily family;
    FormatRoute route;
    std::string_view image_label{};
    Rgb8Capability rgb8{};
    bool camera_raw{};
};
// Discovery and candidate routes only, not claims of verified decoder support.
inline constexpr std::array media_formats{
    FormatEntry{u8".jpg",FormatFamily::image,FormatRoute::native,"JPEG",Rgb8Capability::builtin,false},
    FormatEntry{u8".jpeg",FormatFamily::image,FormatRoute::native,"JPEG",Rgb8Capability::builtin,false},
    FormatEntry{u8".jpe",FormatFamily::image,FormatRoute::native,"JPEG",Rgb8Capability::none,false},
    FormatEntry{u8".jfif",FormatFamily::image,FormatRoute::native,"JPEG",Rgb8Capability::none,false},
    FormatEntry{u8".png",FormatFamily::image,FormatRoute::native,"PNG",Rgb8Capability::builtin,false},
    FormatEntry{u8".apng",FormatFamily::image,FormatRoute::specialized,"APNG",Rgb8Capability::none,false},
    FormatEntry{u8".bmp",FormatFamily::image,FormatRoute::native,"BMP",Rgb8Capability::builtin,false},
    FormatEntry{u8".dib",FormatFamily::image,FormatRoute::specialized,"DIB",Rgb8Capability::none,false},
    FormatEntry{u8".gif",FormatFamily::image,FormatRoute::native,"GIF",Rgb8Capability::builtin,false},
    FormatEntry{u8".webp",FormatFamily::image,FormatRoute::extended_codec,"WebP",Rgb8Capability::builtin,false},
    FormatEntry{u8".tif",FormatFamily::image,FormatRoute::native,"TIFF",Rgb8Capability::builtin,false},
    FormatEntry{u8".tiff",FormatFamily::image,FormatRoute::native,"TIFF",Rgb8Capability::builtin,false},
    FormatEntry{u8".heic",FormatFamily::image,FormatRoute::extended_codec,"HEIF",Rgb8Capability::professional,false},
    FormatEntry{u8".heif",FormatFamily::image,FormatRoute::extended_codec,"HEIF",Rgb8Capability::professional,false},
    FormatEntry{u8".avif",FormatFamily::image,FormatRoute::extended_codec,"AVIF",Rgb8Capability::professional,false},
    FormatEntry{u8".ico",FormatFamily::image,FormatRoute::extended_codec,"ICO",Rgb8Capability::none,false},
    FormatEntry{u8".jxr",FormatFamily::image,FormatRoute::native,"JPEG XR",Rgb8Capability::builtin,false},
    FormatEntry{u8".wdp",FormatFamily::image,FormatRoute::native,"JPEG XR",Rgb8Capability::builtin,false},
    FormatEntry{u8".hdp",FormatFamily::image,FormatRoute::native,"JPEG XR",Rgb8Capability::builtin,false},
    FormatEntry{u8".raw",FormatFamily::image,FormatRoute::specialized,"Camera RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".dng",FormatFamily::image,FormatRoute::specialized,"DNG",Rgb8Capability::professional,true},
    FormatEntry{u8".cr2",FormatFamily::image,FormatRoute::specialized,"Canon RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".cr3",FormatFamily::image,FormatRoute::specialized,"Canon RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".nef",FormatFamily::image,FormatRoute::specialized,"Nikon RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".arw",FormatFamily::image,FormatRoute::specialized,"Sony RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".orf",FormatFamily::image,FormatRoute::specialized,"Olympus RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".raf",FormatFamily::image,FormatRoute::specialized,"Fujifilm RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".rw2",FormatFamily::image,FormatRoute::specialized,"Panasonic RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".pef",FormatFamily::image,FormatRoute::specialized,"Pentax RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".srw",FormatFamily::image,FormatRoute::specialized,"Samsung RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".x3f",FormatFamily::image,FormatRoute::specialized,"Sigma RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".mrw",FormatFamily::image,FormatRoute::specialized,"Minolta RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".jxl",FormatFamily::image,FormatRoute::extended_codec,"JPEG XL",Rgb8Capability::professional,false},
    FormatEntry{u8".jp2",FormatFamily::image,FormatRoute::extended_codec,"JPEG 2000",Rgb8Capability::none,false},
    FormatEntry{u8".j2k",FormatFamily::image,FormatRoute::extended_codec,"JPEG 2000",Rgb8Capability::none,false},
    FormatEntry{u8".tga",FormatFamily::image,FormatRoute::extended_codec,"Targa",Rgb8Capability::none,false},
    FormatEntry{u8".psd",FormatFamily::image,FormatRoute::extended_codec,"PSD",Rgb8Capability::builtin,false},
    FormatEntry{u8".psb",FormatFamily::image,FormatRoute::specialized,"PSB",Rgb8Capability::builtin,false},
    FormatEntry{u8".exr",FormatFamily::image,FormatRoute::extended_codec,"OpenEXR",Rgb8Capability::none,false},
    FormatEntry{u8".hdr",FormatFamily::image,FormatRoute::extended_codec,"Radiance HDR",Rgb8Capability::none,false},
    FormatEntry{u8".ppm",FormatFamily::image,FormatRoute::extended_codec,"PPM",Rgb8Capability::none,false},
    FormatEntry{u8".pgm",FormatFamily::image,FormatRoute::extended_codec,"PGM",Rgb8Capability::none,false},
    FormatEntry{u8".pbm",FormatFamily::image,FormatRoute::extended_codec,"PBM",Rgb8Capability::none,false},
    FormatEntry{u8".pam",FormatFamily::image,FormatRoute::extended_codec,"PAM",Rgb8Capability::none,false},
    FormatEntry{u8".pfm",FormatFamily::image,FormatRoute::extended_codec,"PFM",Rgb8Capability::none,false},
    FormatEntry{u8".svg",FormatFamily::image,FormatRoute::specialized,"SVG",Rgb8Capability::builtin,false},
    FormatEntry{u8".mp4",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".mkv",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".mov",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".m4v",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".webm",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".avi",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".wmv",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".mpeg",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".mpg",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".mts",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".m2ts",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".3gp",FormatFamily::video,FormatRoute::native},
    FormatEntry{u8".3g2",FormatFamily::video,FormatRoute::unqualified},
    FormatEntry{u8".ts",FormatFamily::video,FormatRoute::unqualified},
    FormatEntry{u8".flv",FormatFamily::video,FormatRoute::unqualified},
    FormatEntry{u8".asf",FormatFamily::video,FormatRoute::unqualified},
    FormatEntry{u8".rm",FormatFamily::video,FormatRoute::unqualified},
    FormatEntry{u8".rmvb",FormatFamily::video,FormatRoute::unqualified},
    FormatEntry{u8".ogv",FormatFamily::video,FormatRoute::unqualified},
    FormatEntry{u8".vob",FormatFamily::video,FormatRoute::unqualified},
    FormatEntry{u8".wav",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".flac",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".mp3",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".aac",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".adts",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".m4a",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".m4b",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".ogg",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".oga",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".opus",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".wma",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".aiff",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".aif",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".alac",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".ac3",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".eac3",FormatFamily::audio,FormatRoute::system_codec},
    FormatEntry{u8".dts",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".ape",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".wv",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".amr",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".mka",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".caf",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".au",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".snd",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".mp2",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".mpa",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".tta",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".tak",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".dsf",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".dff",FormatFamily::audio,FormatRoute::extended_codec},
    FormatEntry{u8".m4p",FormatFamily::audio,FormatRoute::specialized},
    FormatEntry{u8".mid",FormatFamily::audio,FormatRoute::specialized},
    FormatEntry{u8".midi",FormatFamily::audio,FormatRoute::specialized},
    FormatEntry{u8".heics",FormatFamily::image,FormatRoute::unqualified,"HEIF sequence",Rgb8Capability::none,false},
    FormatEntry{u8".heifs",FormatFamily::image,FormatRoute::unqualified,"HEIF sequence",Rgb8Capability::none,false},
    FormatEntry{u8".avifs",FormatFamily::image,FormatRoute::unqualified,"AVIF sequence",Rgb8Capability::none,false},
    FormatEntry{u8".crw",FormatFamily::image,FormatRoute::unqualified,"Canon CIFF RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".nrw",FormatFamily::image,FormatRoute::unqualified,"Nikon NRW",Rgb8Capability::professional,true},
    FormatEntry{u8".sr2",FormatFamily::image,FormatRoute::unqualified,"Sony SR2",Rgb8Capability::professional,true},
    FormatEntry{u8".srf",FormatFamily::image,FormatRoute::unqualified,"Sony SRF",Rgb8Capability::professional,true},
    FormatEntry{u8".3fr",FormatFamily::image,FormatRoute::unqualified,"Hasselblad RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".fff",FormatFamily::image,FormatRoute::unqualified,"Hasselblad FFF",Rgb8Capability::professional,true},
    FormatEntry{u8".iiq",FormatFamily::image,FormatRoute::unqualified,"Phase One RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".mos",FormatFamily::image,FormatRoute::unqualified,"Leaf RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".mef",FormatFamily::image,FormatRoute::unqualified,"Mamiya RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".erf",FormatFamily::image,FormatRoute::unqualified,"Epson RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".kdc",FormatFamily::image,FormatRoute::unqualified,"Kodak RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".dcr",FormatFamily::image,FormatRoute::unqualified,"Kodak DCR",Rgb8Capability::professional,true},
    FormatEntry{u8".rwl",FormatFamily::image,FormatRoute::unqualified,"Leica RAW",Rgb8Capability::professional,true},
    FormatEntry{u8".aifc",FormatFamily::audio,FormatRoute::unqualified},
    FormatEntry{u8".m2v",FormatFamily::video,FormatRoute::unqualified}
};
constexpr std::size_t format_count(FormatFamily family) noexcept {
    std::size_t count=0;
    for(const auto& entry:media_formats)if(entry.family==family)++count;
    return count;
}
constexpr char8_t ascii_lower(char8_t c) noexcept {
    return c>=u8'A'&&c<=u8'Z'?static_cast<char8_t>(c-u8'A'+u8'a'):c;
}
constexpr const FormatEntry* find_format(std::u8string_view extension) noexcept {
    for(const auto& entry:media_formats){
        if(entry.extension.size()!=extension.size())continue;
        bool match=true;
        for(std::size_t i=0;i<extension.size();++i)
            if(entry.extension[i]!=ascii_lower(extension[i])){match=false;break;}
        if(match)return &entry;
    }
    return nullptr;
}
constexpr bool valid_format_registry() noexcept {
    for(std::size_t i=0;i<media_formats.size();++i){
        const auto& a=media_formats[i];
        if(a.extension.size()<2||a.extension.front()!=u8'.'||a.family==FormatFamily::unknown)return false;
        if((a.family==FormatFamily::image)!=!a.image_label.empty()||
            (a.family!=FormatFamily::image&&(a.rgb8!=Rgb8Capability::none||a.camera_raw))||
            (a.camera_raw&&a.rgb8!=Rgb8Capability::professional))return false;
        for(const auto c:a.extension)if(c!=ascii_lower(c))return false;
        for(std::size_t j=0;j<i;++j)if(a.extension==media_formats[j].extension)return false;
    }
    return true;
}
static_assert(valid_format_registry());
}
