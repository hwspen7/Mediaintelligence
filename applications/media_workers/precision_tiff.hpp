#pragma once
#include "image_processing/image_precision.hpp"
bool is_precision_tiff(std::span<const std::byte> input);
media::PrecisionImage decode_precision_tiff(std::span<const std::byte> input,unsigned frame);
