#pragma once
#include "storage_engine/file_reader.hpp"

namespace media {
enum class ImageFormat { unknown, png, jpeg, gif, bmp, webp };
enum class ProbeStatus { unknown, header_recognized, incomplete, malformed, resource_limit };
struct ProbeLimits {
    std::uint32_t max_dimension = 32768;
    std::uint64_t max_pixels = 100000000;
};
struct ImageProbe {
    ImageFormat format = ImageFormat::unknown;
    ProbeStatus status = ProbeStatus::unknown;
    std::uint32_t width{}, height{};
};
// Reads no more than 64 KiB. A recognized header is only preliminary evidence,
// never a guarantee of a valid image or permission to invoke an unsafe decoder.
inline constexpr std::size_t image_probe_bytes = 65536;
[[nodiscard]] ImageProbe probe_image_header(std::span<const std::byte> bytes,
    ProbeLimits limits = {});
[[nodiscard]] ImageProbe probe_image_file(const std::filesystem::path& path,
    ProbeLimits limits = {}, std::stop_token stop = {});
}
