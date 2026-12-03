#pragma once
#include "image_processing/visual_features.hpp"
#include <string_view>
namespace media {
inline constexpr unsigned embedding_side=224;
inline constexpr std::size_t embedding_input_count=3ull*embedding_side*embedding_side;
// Exact pixel-area integration in RGB8, followed by CLIP channel normalization.
// A distinct cache key is mandatory: this is not the Pillow reference resize.
inline constexpr std::string_view embedding_preprocessing="rgb224-nchw-color-review-prequantization";
// Area integration of bounded, prequantization review-space RGB values.
// This is a model-domain projection, not a substitute for raw/HDR statistics.
class NativeEmbeddingBuilder {
    unsigned width_,height_;
    std::uint64_t count_{};
    std::vector<double> sums_;
    std::vector<std::uint64_t> weights_;
public:
    NativeEmbeddingBuilder(unsigned width,unsigned height);
    void append(unsigned x,unsigned y,const std::array<double,3>& color);
    [[nodiscard]] std::vector<float> finish()const;
};
[[nodiscard]] std::vector<float> preprocess_embedding(RgbView image,std::stop_token stop={});
}
