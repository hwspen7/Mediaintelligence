#pragma once
#include "storage_engine/image_format_registry.hpp"
#include <cstdint>

namespace media {
enum class ImageRoute { unavailable, legacy, scanlines, typed, sequence, exr };
struct ImageRoutePlan {
    ImageRoute still{};
    std::uint32_t typed_codec{};
    bool sequence_capable{};
};
constexpr ImageRoutePlan image_route(std::u8string_view ext,bool professional) noexcept{
    if(ext==u8".jpg"||ext==u8".jpeg"||ext==u8".jpe"||ext==u8".jfif")return {ImageRoute::scanlines,5,false};
    if(ext==u8".jxr"||ext==u8".wdp"||ext==u8".hdp")return {ImageRoute::typed,13,false};
    if(ext==u8".png")return {ImageRoute::typed,16,true};
    if(ext==u8".psd"||ext==u8".psb")return {ImageRoute::typed,6,false};
    if(ext==u8".pfm")return {ImageRoute::typed,3,false};
    if(ext==u8".hdr")return {ImageRoute::typed,4,false};
    if(ext==u8".tif"||ext==u8".tiff")return {ImageRoute::typed,professional?1u:0u,true};
    if(ext==u8".apng")return {ImageRoute::sequence,0,true};
    if(ext==u8".gif")return {ImageRoute::scanlines,5,true};
    if(ext==u8".webp")return {ImageRoute::scanlines,10,true};
    if(ext==u8".heics"||ext==u8".heifs"||ext==u8".avifs")
        return {professional?ImageRoute::sequence:ImageRoute::unavailable,0,professional};
    if(ext==u8".heic"||ext==u8".heif"||ext==u8".avif"||ext==u8".jxl")
        return {professional?ImageRoute::typed:ImageRoute::unavailable,14,professional};
    if(ext==u8".exr")return {professional?ImageRoute::exr:ImageRoute::unavailable,0,false};
    if(professional_raw_extension(ext))return {professional?ImageRoute::typed:ImageRoute::unavailable,15,false};
    if(ext==u8".bmp"||ext==u8".dib")return {ImageRoute::scanlines,9,false};
    if(ext==u8".jp2"||ext==u8".j2k"||ext==u8".tga"||ext==u8".ico"||
       ext==u8".ppm"||ext==u8".pgm"||ext==u8".pbm"||ext==u8".pam")
        return {professional?ImageRoute::typed:ImageRoute::unavailable,21,false};
    if(ext==u8".svg")return {ImageRoute::legacy,0,false};
    return {};
}
// Review mode may assume sRGB where the codec supports that policy.
// Explicit managed export must never silently return unmanaged samples.
enum class ImageColorIntent { native, review, explicit_managed };
struct ImageColorPlan {
    std::uint32_t codec{};
    bool managed_transport{};
    bool available{};
};
constexpr ImageColorPlan image_color_plan(std::u8string_view ext,bool professional,ImageColorIntent intent) noexcept{
    const auto route=image_route(ext,professional);
    if(route.still==ImageRoute::unavailable)return {};
    if(intent==ImageColorIntent::native)return {route.typed_codec,false,true};
    const bool wic=ext==u8".png"||ext==u8".jpg"||ext==u8".jpeg"||ext==u8".jpe"||ext==u8".jfif";
    const bool tiff=ext==u8".tif"||ext==u8".tiff";
    if(wic)return {intent==ImageColorIntent::explicit_managed?17u:18u,true,true};
    if(tiff&&intent==ImageColorIntent::explicit_managed)return {17,true,true};
    if(ext==u8".webp")return {20,true,true};
    if(route.typed_codec==14)return {19,true,true};
    if(intent==ImageColorIntent::explicit_managed)return {};
    return {route.typed_codec,false,true};
}
constexpr std::string_view route_name(ImageRoute r) noexcept{
    switch(r){
    case ImageRoute::legacy:return "still_rgb";
    case ImageRoute::scanlines:return "scanline_rgb";
    case ImageRoute::typed:return "typed_samples";
    case ImageRoute::sequence:return "sequence";
    case ImageRoute::exr:return "exr_channels";
    default:return "unavailable";
    }
}
}
