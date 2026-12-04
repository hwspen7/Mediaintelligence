#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <string_view>

namespace media {
// Discovery is independent from decoding. A listed extension is never a
// promise that the native worker can decode it or preserve its color data.
struct ImageFormatEntry {
    std::u8string_view extension;
    std::string_view format;
    bool native_rgb8_single_frame;
};

inline constexpr bool professional_raw_available=
#ifdef MEDIA_PROFESSIONAL_CODECS
    true;
#else
    false;
#endif
[[nodiscard]] inline constexpr bool professional_raw_extension(std::u8string_view e){
    return e==u8".dng"||e==u8".cr2"||e==u8".cr3"||e==u8".nef"||e==u8".arw"||
        e==u8".raf"||e==u8".orf"||e==u8".rw2"||e==u8".pef"||
        e==u8".crw"||
        e==u8".nrw"||
        e==u8".sr2"||
        e==u8".srf"||
        e==u8".srw"||
        e==u8".3fr"||
        e==u8".fff"||
        e==u8".iiq"||
        e==u8".mos"||
        e==u8".mef"||
        e==u8".mrw"||
        e==u8".erf"||
        e==u8".kdc"||
        e==u8".dcr"||
        e==u8".rwl"||
        e==u8".x3f"||
        e==u8".raw";
}
inline constexpr std::array<ImageFormatEntry,62> image_format_registry{{
    ImageFormatEntry{u8".jpg","JPEG",true}, {u8".jpeg","JPEG",true},
    {u8".png","PNG",true}, {u8".apng","APNG",false}, {u8".bmp","BMP",true},
    {u8".gif","GIF",true}, {u8".tif","TIFF",true}, {u8".tiff","TIFF",true},
    {u8".webp","WebP",true}, {u8".heic","HEIF",professional_raw_available},
    {u8".heif","HEIF",professional_raw_available}, {u8".avif","AVIF",professional_raw_available}, {u8".heics","HEIF sequence",false},
    {u8".heifs","HEIF sequence",false}, {u8".avifs","AVIF sequence",false},
    {u8".jxl","JPEG XL",professional_raw_available}, {u8".dng","DNG",professional_raw_available},
    {u8".cr2","Canon RAW",professional_raw_available}, {u8".cr3","Canon RAW",professional_raw_available},
    {u8".nef","Nikon RAW",professional_raw_available}, {u8".arw","Sony RAW",professional_raw_available},
    {u8".raf","Fujifilm RAW",professional_raw_available}, {u8".orf","Olympus RAW",professional_raw_available},
    {u8".rw2","Panasonic RAW",professional_raw_available}, {u8".pef","Pentax RAW",professional_raw_available},
    {u8".exr","OpenEXR",false}, {u8".hdr","Radiance HDR",false},
    {u8".pfm","PFM",false}, {u8".psd","PSD",true}, {u8".psb","PSB",true},
    {u8".svg","SVG",true}, {u8".jxr","JPEG XR",true}, {u8".wdp","JPEG XR",true}, {u8".hdp","JPEG XR",true},
    {u8".crw","Canon CIFF RAW",professional_raw_available},
    {u8".nrw","Nikon NRW",professional_raw_available},
    {u8".sr2","Sony SR2",professional_raw_available},
    {u8".srf","Sony SRF",professional_raw_available},
    {u8".srw","Samsung RAW",professional_raw_available},
    {u8".3fr","Hasselblad RAW",professional_raw_available},
    {u8".fff","Hasselblad FFF",professional_raw_available},
    {u8".iiq","Phase One RAW",professional_raw_available},
    {u8".mos","Leaf RAW",professional_raw_available},
    {u8".mef","Mamiya RAW",professional_raw_available},
    {u8".mrw","Minolta RAW",professional_raw_available},
    {u8".erf","Epson RAW",professional_raw_available},
    {u8".kdc","Kodak RAW",professional_raw_available},
    {u8".dcr","Kodak DCR",professional_raw_available},
    {u8".rwl","Leica RAW",professional_raw_available},
    {u8".x3f","Sigma RAW",professional_raw_available},
    {u8".raw","Camera RAW",professional_raw_available},
    {u8".jpe","JPEG",false},
    {u8".jfif","JPEG",false},
    {u8".dib","DIB",false},
    {u8".ico","ICO",false},
    {u8".jp2","JPEG 2000",false},
    {u8".j2k","JPEG 2000",false},
    {u8".tga","Targa",false},
    {u8".ppm","PPM",false},
    {u8".pgm","PGM",false},
    {u8".pbm","PBM",false},
    {u8".pam","PAM",false}
}};

[[nodiscard]] inline constexpr const ImageFormatEntry* find_image_format(std::u8string_view extension){
    for(const auto& item:image_format_registry)
        if(item.extension==extension)return &item;
    return nullptr;
}
[[nodiscard]] inline const ImageFormatEntry* image_format_for_path(const std::filesystem::path& path){
    auto extension=path.extension().u8string();
    for(auto& ch:extension)if(ch>=u8'A'&&ch<=u8'Z')ch=static_cast<char8_t>(ch-u8'A'+u8'a');
    return find_image_format(extension);
}
}
