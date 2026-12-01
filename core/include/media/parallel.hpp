#pragma once
#include <cstddef>
#include <functional>
#include <stop_token>

namespace media {
// Calls task once per index on success. At most workers tasks run concurrently.
// Cancellation and exceptions stop further admission when observed; tasks already
// admitted may still enter the callback and must cooperate with its stop token.
[[nodiscard]] bool parallel_for(std::size_t count, unsigned workers,
    std::stop_token stop, const std::function<void(std::size_t, std::stop_token)>& task);
}
