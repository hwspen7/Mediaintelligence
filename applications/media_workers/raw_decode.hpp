#pragma once
#include "image_processing/bmp_decode.hpp"
namespace media_worker {
// Develop actual sensor data into the existing rendered RGB8 domain.
media::DecodedDimensions decode_raw_image(std::span<const std::byte> input,std::span<std::byte> output);
}
