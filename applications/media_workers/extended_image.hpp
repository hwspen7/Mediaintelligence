#pragma once
#include "image_processing/bmp_decode.hpp"
namespace media_worker {
media::DecodedDimensions decode_extended_image(std::span<const std::byte> input,std::span<std::byte> output);
}
