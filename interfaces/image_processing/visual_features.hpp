#pragma once
#include "image_processing/bmp_decode.hpp"
#include <array>
#include <stop_token>
#include <span>
#include <cstdint>
#include <string_view>
namespace media {
inline constexpr unsigned visual_grid_side=8;
inline constexpr unsigned visual_dimensions=visual_grid_side*visual_grid_side*3;
struct RgbView {
    unsigned width{},height{};
    std::span<const std::byte> pixels;
    std::string_view sample_domain{"native_rgb8"};
    // Optional verified model tensor, built before display quantization.
    // Lifetime is the synchronous pixel visitor only.
    std::span<const float> native_embedding_input{};
};
struct VisualGrid {
    unsigned width{},height{};
    std::array<float,visual_dimensions> values{};
};
struct ImageSignature {
    // Full image, center half, then four quadrants. Pixel-space regions,
    // not a claim of arbitrary crop or perspective invariance.
    std::array<VisualGrid,6> regions;
};
struct VisualMatch {
    double similarity{};
    unsigned left_region{},right_region{},quarter_turns{};
};
[[nodiscard]] ImageSignature describe_image(RgbView image,std::stop_token stop={});
[[nodiscard]] double compare_grids(const VisualGrid& left,const VisualGrid& right,unsigned quarter_turns=0);
[[nodiscard]] VisualMatch compare_images(const ImageSignature& left,const ImageSignature& right,bool allow_crop=true);
struct FrameSignature {
    std::uint64_t milliseconds{};
    VisualGrid grid;
};
struct ClipMatch {
    std::size_t left_start{},right_start{},frames{};
    double mean_similarity{};
};
// Exact diagonal alignment over uniformly sampled, ordered frames. No
// speed-change, frame insertion or variable-rate alignment guarantee.
[[nodiscard]] ClipMatch match_clip(std::span<const FrameSignature> left,
    std::span<const FrameSignature> right,double threshold,std::size_t minimum_frames,
    std::stop_token stop={});
struct BinaryMetrics {
    std::uint64_t true_positive{},false_positive{},true_negative{},false_negative{};
    [[nodiscard]] double precision() const noexcept;
    [[nodiscard]] double recall() const noexcept;
    [[nodiscard]] double f1() const noexcept;
};
struct LabeledScore {double score;bool positive;};
[[nodiscard]] BinaryMetrics evaluate_scores(std::span<const LabeledScore> observations,double threshold);
}
