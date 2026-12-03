#pragma once
#include "image_processing/image_precision.hpp"
namespace media_worker {
bool is_exr(std::span<const std::byte> input);
media::PrecisionImage decode_exr_precision(std::span<const std::byte> input,unsigned index);
}
