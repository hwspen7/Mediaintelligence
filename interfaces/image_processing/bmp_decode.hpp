#pragma once
#include "system_security/worker_containment.hpp"
#include <vector>
namespace media {
inline constexpr std::size_t bmp_ipc_limit=32*1024*1024;
inline constexpr std::size_t bmp_response_header=40;
struct DecodedDimensions{std::uint32_t width{},height{};std::size_t bytes{};};
struct DecodedImage{
    DecodedDimensions dimensions;
    std::vector<std::byte> rgb;
};
// Strict subset: 24-bit BI_RGB BITMAPINFOHEADER only. Produces top-down RGB8.
// No compressed, palette, extended header or external metadata support.
[[nodiscard]] DecodedDimensions decode_bmp_rgb(std::span<const std::byte> input,
    std::span<std::byte> output);
// Windows image worker with explicit shared-memory handles, fixed-size output,
// Job Object containment, explicit environment and process mitigations.
// The legacy function name is retained for source compatibility. Explicit
// Windows codec classes are used for supported single-frame images; optional
// codecs may be unavailable. RGB8 conversion does not preserve alpha, EXIF orientation or ICC.
// Not filesystem/network or hostile-code isolation.
[[nodiscard]] DecodedImage decode_bmp_in_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    std::span<const std::byte> input,std::size_t output_limit=bmp_ipc_limit,
    WorkerLimits limits={},std::stop_token stop={});
}
