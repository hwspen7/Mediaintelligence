#pragma once
#include <array>
#include <string_view>
#include "storage_engine/media_formats.hpp"
namespace media {
inline constexpr auto audio_extensions=[]{
    std::array<std::u8string_view,format_count(FormatFamily::audio)> result{};
    std::size_t i=0;
    for(const auto& entry:media_formats)if(entry.family==FormatFamily::audio)result[i++]=entry.extension;
    return result;
}();
inline constexpr bool audio_extension(std::u8string_view value) noexcept{
    const auto* entry=find_format(value);
    return entry&&entry->family==FormatFamily::audio;
}
}
