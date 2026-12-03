#pragma once
#include "image_processing/image_precision.hpp"
#include <optional>
namespace media_worker {
// Direct uncompressed CFA DNG route; unsupported layouts defer to LibRaw.
std::optional<media::PrecisionImage> decode_simple_dng(std::span<const std::byte> input,unsigned index);
}
