#pragma once
#include <cstddef>
#include <functional>
#include <stop_token>

namespace media {
class TaskLifecycle;
// Calls task once per index on success. At most workers tasks run concurrently.
// Cancellation and exceptions stop further admission when observed; tasks already
// admitted may still enter the callback and must cooperate with its stop token.
[[nodiscard]] bool parallel_for(std::size_t count, unsigned workers,
    std::stop_token stop, const std::function<void(std::size_t, std::stop_token)>& task);
// Owns the lifecycle from pending to terminal. Pause is cooperative at work
// item boundaries; in-flight callbacks may finish. A cancelled/failed group
// does not imply side effects of its callbacks were rolled back.
[[nodiscard]] bool parallel_for_controlled(std::size_t count,unsigned workers,
    TaskLifecycle& control,const std::function<void(std::size_t,std::stop_token)>& task);
}
