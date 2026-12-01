#pragma once
#include <filesystem>

namespace media {
// Create a NEW directory under an existing trusted local parent. Never adopt,
// overwrite or delete an existing path. On Windows uses a protected ACL for
// the current user and SYSTEM; Linux requests owner-only mode. Not a boundary
// against the same user, privileged code or a hostile parent directory.
[[nodiscard]] std::filesystem::path create_private_workspace(
    const std::filesystem::path& directory);
}
