#pragma once
#include "execution_runtime/platform_resources.hpp"

#ifdef __linux__
namespace media {
// Resolve Linux kernel block topology. The sysfs root parameter exists for
// hermetic fixtures; production discovery always passes /sys. Disk numbers
// encode kernel major/minor and are valid only for the current boot.
[[nodiscard]] StorageTopology discover_linux_block_topology(const std::filesystem::path& sysfs,
    unsigned device_major,unsigned device_minor);
}
#endif
