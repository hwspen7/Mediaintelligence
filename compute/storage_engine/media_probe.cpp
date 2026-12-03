#include "storage_engine/media_probe.hpp"
#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace media {
namespace {
using Bytes = std::span<const std::byte>;
unsigned u(Bytes b, std::size_t i) { return std::to_integer<unsigned>(b[i]); }
bool text_at(Bytes b, std::size_t offset, std::string_view text) {
    if (offset > b.size() || text.size() > b.size() - offset) return false;
    for (std::size_t i = 0; i < text.size(); ++i)
        if (u(b, offset+i) != static_cast<unsigned char>(text[i])) return false;
    return true;
}
std::uint32_t be32(Bytes b, std::size_t i) {
    return (u(b,i)<<24) | (u(b,i+1)<<16) | (u(b,i+2)<<8) | u(b,i+3);
}
std::uint32_t le32(Bytes b, std::size_t i) {
    return u(b,i) | (u(b,i+1)<<8) | (u(b,i+2)<<16) | (u(b,i+3)<<24);
}
std::uint32_t le24(Bytes b, std::size_t i) {
    return u(b,i) | (u(b,i+1)<<8) | (u(b,i+2)<<16);
}
std::uint32_t le16(Bytes b, std::size_t i) { return u(b,i) | (u(b,i+1)<<8); }
std::uint32_t be16(Bytes b, std::size_t i) { return (u(b,i)<<8) | u(b,i+1); }
ImageProbe dims(ImageFormat format, std::uint32_t w, std::uint32_t h, ProbeLimits limits) {
    if (!w || !h) return {format, ProbeStatus::malformed, w, h};
    if (w > limits.max_dimension || h > limits.max_dimension ||
        static_cast<std::uint64_t>(w) * h > limits.max_pixels)
        return {format, ProbeStatus::resource_limit, w, h};
    return {format, ProbeStatus::header_recognized, w, h};
}
std::uint32_t crc32(Bytes bytes) {
    std::uint32_t crc = 0xffffffffu;
    for (const auto byte : bytes) {
        crc ^= std::to_integer<unsigned>(byte);
        for (unsigned i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
ImageProbe png(Bytes b, ProbeLimits limits) {
    constexpr auto format = ImageFormat::png;
    if (b.size() < 33) return {format, ProbeStatus::incomplete};
    if (be32(b,8) != 13 || !text_at(b,12,"IHDR") ||
        crc32(b.subspan(12,17)) != be32(b,29))
        return {format, ProbeStatus::malformed};
    const auto depth = u(b,24), color = u(b,25);
    const bool valid_depth =
        (color == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) ||
        (color == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
        ((color == 2 || color == 4 || color == 6) && (depth == 8 || depth == 16));
    if (!valid_depth || u(b,26) != 0 || u(b,27) != 0 || u(b,28) > 1)
        return {format, ProbeStatus::malformed};
    return dims(format, be32(b,16), be32(b,20), limits);
}
bool sof(unsigned marker) {
    return marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 &&
        marker != 0xc8 && marker != 0xcc;
}
ImageProbe jpeg(Bytes b, ProbeLimits limits) {
    constexpr auto format = ImageFormat::jpeg;
    std::size_t i = 2;
    while (i < b.size()) {
        if (u(b,i++) != 0xff) return {format, ProbeStatus::malformed};
        while (i < b.size() && u(b,i) == 0xff) ++i;
        if (i == b.size()) break;
        const auto marker = u(b,i++);
        if (marker == 0 || marker == 0xd8 || marker == 0xd9 || marker == 0xda ||
            (marker >= 0xd0 && marker <= 0xd7))
            return {format, ProbeStatus::malformed};
        if (marker == 1) continue;
        if (b.size()-i < 2) break;
        const auto length = be16(b,i);
        if (length < 2) return {format, ProbeStatus::malformed};
        if (length > b.size()-i) break;
        if (sof(marker)) {
            if (length < 8) return {format, ProbeStatus::malformed};
            const auto components = u(b,i+7);
            if (!components || length != 8u + 3u*components)
                return {format, ProbeStatus::malformed};
            const auto precision = u(b,i+2);
            if (precision < 2 || precision > 16) return {format, ProbeStatus::malformed};
            return dims(format, be16(b,i+5), be16(b,i+3), limits);
        }
        i += length;
    }
    return {format, ProbeStatus::incomplete};
}
ImageProbe bmp(Bytes b, ProbeLimits limits) {
    constexpr auto format = ImageFormat::bmp;
    if (b.size() < 26) return {format, ProbeStatus::incomplete};
    const auto header = le32(b,14);
    if (header == 12) {
        if (le16(b,22) != 1) return {format, ProbeStatus::malformed};
        return dims(format, le16(b,18), le16(b,20), limits);
    }
    if (header < 40) return {format, ProbeStatus::malformed};
    if (header > b.size()-14) return {format, ProbeStatus::incomplete};
    const auto w = le32(b,18), raw_h = le32(b,22);
    if ((w & 0x80000000u) || le16(b,26) != 1)
        return {format, ProbeStatus::malformed};
    const auto h = raw_h & 0x80000000u ? 0u-raw_h : raw_h;
    return dims(format, w, h, limits);
}
ImageProbe webp(Bytes b, ProbeLimits limits) {
    constexpr auto format = ImageFormat::webp;
    if (b.size() < 20) return {format, ProbeStatus::incomplete};
    const auto riff = le32(b,4), chunk = le32(b,16);
    if (riff < 12 || static_cast<std::uint64_t>(chunk) + (chunk & 1u) > riff-12u)
        return {format, ProbeStatus::malformed};
    if (text_at(b,12,"VP8X")) {
        if (chunk != 10) return {format, ProbeStatus::malformed};
        if (b.size() < 30) return {format, ProbeStatus::incomplete};
        if ((u(b,20) & 0xc1u) || u(b,21) || u(b,22) || u(b,23))
            return {format, ProbeStatus::malformed};
        return dims(format, le24(b,24)+1, le24(b,27)+1, limits);
    }
    if (text_at(b,12,"VP8L")) {
        if (chunk < 5) return {format, ProbeStatus::malformed};
        if (b.size() < 25) return {format, ProbeStatus::incomplete};
        const auto bits = le32(b,21);
        if (u(b,20) != 0x2f || (bits >> 29) != 0) return {format, ProbeStatus::malformed};
        return dims(format, (bits & 0x3fffu)+1, ((bits>>14)&0x3fffu)+1, limits);
    }
    if (text_at(b,12,"VP8 ")) {
        if (chunk < 10) return {format, ProbeStatus::malformed};
        if (b.size() < 30) return {format, ProbeStatus::incomplete};
        if ((u(b,20)&1u) || u(b,23)!=0x9d || u(b,24)!=1 || u(b,25)!=0x2a)
            return {format, ProbeStatus::malformed};
        return dims(format, le16(b,26)&0x3fffu, le16(b,28)&0x3fffu, limits);
    }
    return {format, ProbeStatus::incomplete};
}
}
ImageProbe probe_image_header(std::span<const std::byte> bytes, ProbeLimits limits) {
    if (!limits.max_dimension || !limits.max_pixels) throw std::invalid_argument("Invalid image probe limits");
    const auto b = bytes.first(std::min(bytes.size(), image_probe_bytes));
    if (b.size() >= 8 && u(b,0)==0x89 && text_at(b,1,"PNG\r\n\x1a\n")) return png(b,limits);
    if (b.size() >= 2 && u(b,0)==0xff && u(b,1)==0xd8) return jpeg(b,limits);
    if (text_at(b,0,"GIF87a") || text_at(b,0,"GIF89a")) {
        if (b.size()<13) return {ImageFormat::gif,ProbeStatus::incomplete};
        return dims(ImageFormat::gif,le16(b,6),le16(b,8),limits);
    }
    if (text_at(b,0,"BM")) return bmp(b,limits);
    if (text_at(b,0,"RIFF") && text_at(b,8,"WEBP")) return webp(b,limits);
    return {};
}
ImageProbe probe_image_file(const std::filesystem::path& path, ProbeLimits limits, std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
    FileReader reader(path);
    const auto before = reader.identity();
    std::vector<std::byte> bytes(static_cast<std::size_t>(
        std::min<std::uint64_t>(before.size,image_probe_bytes)));
    std::size_t total{};
    while (total < bytes.size()) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto count = reader.read(std::span(bytes).subspan(total));
        if (!count) throw std::runtime_error("Image changed during probe");
        total += count;
    }
    if (stop.stop_requested()) throw Cancelled{};
    FileReader current(path);
    if (reader.identity()!=before || current.identity()!=before)
        throw std::runtime_error("Image changed during probe");
    return probe_image_header(bytes,limits);
}
}
