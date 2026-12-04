#pragma once
#include "image_processing/bmp_decode.hpp"
#include <functional>
namespace media_worker {
using ExtendedRasterSink=std::function<void(unsigned,unsigned,std::span<const std::byte>)>;
void decode_extended_image(std::span<const std::byte> input,const ExtendedRasterSink& sink);
}
