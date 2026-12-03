#pragma once
#include "image_processing/bmp_decode.hpp"
// Built-in Windows codecs only, inside the restricted media worker.
[[nodiscard]] media::DecodedDimensions decode_image_rgb(std::span<const std::byte> input,std::span<std::byte> output,bool color_managed=false);
