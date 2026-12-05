#pragma once
#include "image_processing/visual_features.hpp"
#include "storage_engine/media_codec.hpp"
#include "image_processing/image_detail.hpp"
#include "image_processing/local_geometry.hpp"
#include "perceptual_quality/quality_analysis.hpp"
#include <functional>
#include <optional>
namespace media {
inline constexpr std::size_t video_sample_limit=2048; // per worker response
inline constexpr unsigned video_timeline_limit=65536;
// The inherited IStream uses checked 64-bit offsets; this bounds the
// container extent separately from decoded samples and worker memory.
inline constexpr std::uint64_t video_source_size_limit=256ull*1024*1024*1024;
inline constexpr std::uint32_t video_more_flag=0x80000000u;
inline constexpr unsigned video_all_frames_period=0; // exclusive to quality streaming
inline constexpr unsigned video_all_frames_mode=8;
inline constexpr bool video_period_supported(unsigned period) noexcept {
    return period==250||period==1000||period==5000;
}
inline constexpr std::size_t video_detail_offset=16+visual_dimensions;
inline constexpr std::size_t video_rgb_detail_offset=video_detail_offset+detail_side*detail_side;
inline constexpr std::size_t video_color_offset=video_rgb_detail_offset+detail_side*detail_side*3;
inline constexpr std::size_t video_quality_offset=video_color_offset+4;
inline constexpr std::size_t video_precise_offset=video_quality_offset+68;
inline constexpr std::size_t video_precise_channels=detail_side*detail_side*3;
inline constexpr std::size_t video_precise_visual_offset=video_precise_offset+2*video_precise_channels;
inline constexpr std::size_t video_codec_offset=video_precise_visual_offset+2*visual_dimensions;
inline constexpr std::size_t video_tags_offset=video_codec_offset+4;
inline constexpr std::size_t video_transfer_offset=video_tags_offset+4;
inline constexpr std::size_t video_hdr_metadata_offset=video_transfer_offset+4;
inline constexpr std::size_t video_source_depth_offset=video_hdr_metadata_offset+4;
inline constexpr std::size_t video_sample_wire_bytes=video_source_depth_offset+4;
// Versioned worker request: stale workers cannot silently produce the old wire shape.
inline constexpr std::uint32_t video_wire_version=14;
inline constexpr unsigned video_geometry_side=96;
inline constexpr std::size_t video_geometry_point_limit=48;
inline constexpr std::size_t video_geometry_point_bytes=76;
inline constexpr std::size_t video_geometry_offset=video_sample_wire_bytes;
inline constexpr std::size_t video_geometry_sample_wire_bytes=video_geometry_offset+4+video_geometry_point_limit*video_geometry_point_bytes;
static_assert(4+video_sample_limit*video_geometry_sample_wire_bytes<=bmp_ipc_limit);
inline constexpr std::size_t video_all_frames_wire_bytes=video_sample_wire_bytes+2*28;
static_assert(4+video_sample_limit*video_all_frames_wire_bytes<=bmp_ipc_limit);
inline constexpr std::size_t video_request_bytes=36;
struct VideoSample {
    FrameSignature frame; // nominal uniform sample grid
    std::uint32_t actual_milliseconds{};
    ImageDetail detail{};
    bool has_detail{};
    std::array<std::byte,detail_side*detail_side*3> rgb_detail{};
    std::array<std::uint16_t,video_precise_channels> precise_rgb16{};
    unsigned color_profile{}; // 0 SDR8, 1-3 P010 SDR/PQ/HLG, 4-6 professional RGB16 SDR/PQ/HLG
    std::optional<PixelQuality> pixel_quality{};
    std::optional<LocalFeatures> geometry{};
    std::optional<QualityPyramid> quality_pyramid{};
    SourceCodec source_codec{SourceCodec::unknown};
    SourceTagPresence container_tags{SourceTagPresence::unknown};
    SourceTransfer source_transfer{SourceTransfer::unknown};
    unsigned source_hdr_metadata{}; // observed mastering display, CLL, HDR10+ and Dolby Vision side data; not format certification
    unsigned source_bit_depth{};
};
// Only high-depth qualified packets carry independent 16-bit review values.
inline std::vector<double> video_precise_rgb(const VideoSample& sample){
    if(!sample.color_profile)return {};
    std::vector<double> out;out.reserve(sample.precise_rgb16.size());
    for(auto v:sample.precise_rgb16)out.push_back(v/65535.);
    return out;
}
struct VideoObservation {
    FileIdentity identity;
    unsigned period_ms{};
    std::vector<VideoSample> samples;
};
struct VideoMatch {
    ClipMatch alignment;
    double left_coverage{},right_coverage{};
};
// Windows-only CPU Media Foundation worker (ISO BMFF/EBML, H.264, HEVC, AV1, VP9 when installed), operating on an inherited read-only
// source handle. No whole-file allocation or path is passed to the codec.
// Reject unsupported codecs, incomplete sampling and resource-limit failures.
[[nodiscard]] VideoObservation observe_video(const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const std::filesystem::path& workspace,
    const std::filesystem::path& source,unsigned period_ms=5000,
    WorkerLimits limits={256*1024*1024,120000},std::stop_token stop={});
struct VideoPage {FileIdentity identity;std::vector<VideoSample> samples;bool more{};};
// Replay from the first decoded picture to preserve the content-relative clock.
// Bounded response; no seek approximation. A page does not assert whole-file coverage.
[[nodiscard]] VideoPage observe_video_page(const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const std::filesystem::path& workspace,
    const std::filesystem::path& source,unsigned period_ms,unsigned first,unsigned count,
    WorkerLimits limits={256*1024*1024,120000},std::stop_token stop={});
// The visitor receives provisional validated pages, synchronously, before reuse.
// Publish durable results only after the returned summary confirms EOF.
struct VideoStreamSummary {FileIdentity identity;std::size_t samples{},pages{};unsigned period_ms{};};
using VideoPageVisitor=std::function<void(std::span<const VideoSample>)>;
[[nodiscard]] VideoStreamSummary stream_video_pages(const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const std::filesystem::path& workspace,
    const std::filesystem::path& source,unsigned period_ms,unsigned total_budget,
    unsigned page_capacity,const VideoPageVisitor& visitor,
    WorkerLimits limits={256*1024*1024,120000},std::stop_token stop={},bool full_quality=false,bool full_geometry=false);
// Compatibility collector with explicit total memory budget.
[[nodiscard]] VideoObservation observe_video_paged(const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const std::filesystem::path& workspace,
    const std::filesystem::path& source,unsigned period_ms,unsigned total_budget,
    WorkerLimits limits={256*1024*1024,120000},std::stop_token stop={},bool full_geometry=false);
// Validate wire payload independently of the worker. No partial output accepted.
[[nodiscard]] std::vector<VideoSample> parse_video_samples(std::span<const std::byte> payload,unsigned period_ms,unsigned first=0,bool full_geometry=false);
[[nodiscard]] VideoMatch compare_video(const VideoObservation& left,const VideoObservation& right,
    double threshold,std::size_t minimum_frames,std::stop_token stop={});
}
