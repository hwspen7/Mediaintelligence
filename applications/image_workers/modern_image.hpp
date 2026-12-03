#pragma once
#include "image_processing/bmp_decode.hpp"
#include "image_processing/image_precision.hpp"
namespace media_worker {
enum class ModernImageKind { none, heif, jxl };
ModernImageKind modern_image_kind(std::span<const std::byte> input);
media::DecodedDimensions decode_modern_rgb(std::span<const std::byte> input,std::span<std::byte> output);
media::PrecisionImage decode_modern_color(std::span<const std::byte> input,unsigned index);
media::PrecisionImage decode_modern_precision(std::span<const std::byte> input,unsigned index);
}
