#pragma once
#include "image_processing/bmp_decode.hpp"
// Content-dispatched native and optional static codecs inside the restricted media worker.
[[nodiscard]] media::DecodedDimensions decode_image_rgb(std::span<const std::byte> input,std::span<std::byte> output);
