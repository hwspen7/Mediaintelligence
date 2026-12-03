#pragma once
#include "image_processing/visual_features.hpp"
#include <string_view>
namespace media {
inline constexpr unsigned embedding_side=224;
inline constexpr std::size_t embedding_input_count=3ull*embedding_side*embedding_side;
// Exact pixel-area integration in RGB8, followed by CLIP channel normalization.
// A distinct cache key is mandatory: this is not the Pillow reference resize.
inline constexpr std::string_view embedding_preprocessing="rgb224-nchw-area-clip-v1";
[[nodiscard]] std::vector<float> preprocess_embedding(RgbView image,std::stop_token stop={});
}
