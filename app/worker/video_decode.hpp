#pragma once
#include <span>
#include <cstddef>
#include <functional>
std::size_t decode_video_samples(std::span<const std::byte> request,std::span<std::byte> response,
    const std::function<void(std::size_t)>& publish_page={});
