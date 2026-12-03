#pragma once
#include "image_processing/image_precision.hpp"
namespace media_worker {
media::PrecisionImage decode_camera_color(std::span<const std::byte> input,unsigned index);
}
