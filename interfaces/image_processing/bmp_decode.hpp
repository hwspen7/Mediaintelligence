#pragma once
#include "system_security/worker_containment.hpp"
#include <vector>
namespace media {
inline constexpr std::size_t bmp_ipc_limit=32*1024*1024;
// Analysis limits are independent of the size of a single IPC message.
inline constexpr std::uint32_t rgb_analysis_dimension=32768;
inline constexpr std::uint64_t rgb_analysis_pixels=64ull*1024*1024;
inline constexpr std::size_t rgb_analysis_bytes=static_cast<std::size_t>(rgb_analysis_pixels)*3;
inline constexpr bool valid_analysis_geometry(unsigned w,unsigned h) noexcept{
    return w&&h&&w<=rgb_analysis_dimension&&h<=rgb_analysis_dimension&&
        static_cast<std::uint64_t>(w)*h<=rgb_analysis_pixels;
}
inline constexpr std::uint64_t still_source_limit=1024ull*1024*1024;
// Explicit bounded native decoder policy; the old 32 MiB IPC limit is unchanged.
inline constexpr std::size_t large_still_worker_memory=static_cast<std::size_t>(2ull*1024*1024*1024);
inline constexpr WorkerLimits large_image_limits(std::uint32_t timeout=600000) noexcept{
    return {large_still_worker_memory,timeout,WorkerIsolation::app_container};
}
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
// Windows-only BMP/PNG/JPEG worker with explicit shared-memory handles, fixed-size output
// and Job Object containment, explicit environment and process mitigations.
// The legacy function name is retained for source compatibility. PNG/JPEG
// use built-in Windows codecs; alpha, EXIF orientation and ICC are not applied.
// Not filesystem/network or hostile-code isolation.
[[nodiscard]] DecodedImage decode_bmp_in_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    std::span<const std::byte> input,std::size_t output_limit=bmp_ipc_limit,
    WorkerLimits limits={},std::stop_token stop={},bool color_managed=false,bool raw_image=false);
}
