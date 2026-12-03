#pragma once
#include <cstddef>
#include <span>
std::size_t decode_precision_image(std::span<const std::byte> request,std::span<std::byte> output);
