#pragma once
#include <array>
#include <string_view>
#include "storage_engine/media_formats.hpp"
namespace media {
inline constexpr std::array<std::u8string_view,22> audio_extensions{
    u8".wav",u8".flac",u8".mp3",u8".m4a",u8".aif",u8".aiff",u8".aifc",u8".au",u8".snd",u8".caf",
    u8".aac",u8".ogg",u8".oga",u8".opus",u8".alac",u8".wma",u8".ac3",u8".eac3",u8".dts",u8".wv",u8".ape",u8".tta"};
inline constexpr bool audio_extension(std::u8string_view value) noexcept{
    const auto* entry=find_format(value);
    return entry&&entry->family==FormatFamily::audio;
}
}
