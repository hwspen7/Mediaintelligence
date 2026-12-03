#pragma once
#include "system_security/integrity.hpp"
#include <chrono>

namespace media {
enum class WorkerIsolation { restricted_token, app_container };
struct WorkerLimits {
    std::size_t memory_bytes=256*1024*1024;
    std::uint32_t timeout_ms=30000;
    WorkerIsolation isolation=WorkerIsolation::restricted_token;
};
enum class WorkerOutcome { exited, timed_out, cancelled };
struct WorkerResult {
    WorkerOutcome outcome{};
    std::uint32_t exit_code{};
};
// Launch only a trusted, digest-pinned application worker, never a media file.
// Windows Job Object bounds process memory, child count and lifetime. This is
// resource containment, NOT a security sandbox: filesystem/network permissions
// are still those of the current user. No shell or inherited handles are used.
[[nodiscard]] WorkerResult run_contained_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected, const std::filesystem::path& working_directory,
    const std::string& mode, WorkerLimits limits={},std::stop_token stop={});
}
