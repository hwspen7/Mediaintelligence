#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include "storage_engine/media_formats.hpp"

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
    const auto* entry=find_format(e);
    return entry&&entry->camera_raw;
}
inline constexpr auto image_format_registry=[]{
    std::array<ImageFormatEntry,format_count(FormatFamily::image)> result{};
    std::size_t i=0;
    for(const auto& entry:media_formats)if(entry.family==FormatFamily::image)
        result[i++]={entry.extension,entry.image_label,entry.rgb8==Rgb8Capability::builtin||
            (entry.rgb8==Rgb8Capability::professional&&professional_raw_available)};
    return result;
}();

[[nodiscard]] inline constexpr const ImageFormatEntry* find_image_format(std::u8string_view extension){
    const auto* entry=find_format(extension);
    if(!entry||entry->family!=FormatFamily::image)return nullptr;
    for(const auto& item:image_format_registry)
        if(item.extension==entry->extension)return &item;
    return nullptr;
}
[[nodiscard]] inline const ImageFormatEntry* image_format_for_path(const std::filesystem::path& path){
    auto extension=path.extension().u8string();
    for(auto& ch:extension)if(ch>=u8'A'&&ch<=u8'Z')ch=static_cast<char8_t>(ch-u8'A'+u8'a');
    return find_image_format(extension);
}
}
