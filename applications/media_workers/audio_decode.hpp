#pragma once
#include <span>
#include <cstddef>
std::size_t decode_audio_samples(std::span<const std::byte> request,std::span<std::byte> response);
