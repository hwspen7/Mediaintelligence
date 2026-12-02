#pragma once
#include <filesystem>

namespace media {
// Create a NEW directory under an existing trusted local parent. Never adopt,
// overwrite or delete an existing path. On Windows uses a protected ACL for
// the current user and SYSTEM; Linux requests owner-only mode. Not a boundary
// against the same user, privileged code or a hostile parent directory.
[[nodiscard]] std::filesystem::path create_private_workspace(
    const std::filesystem::path& directory);
void verify_private_workspace(const std::filesystem::path& directory);
struct WorkspaceLayout {
    std::filesystem::path root, cache, models, receipts, diagnostics, temporary;
};
// Explicit initial creation or reopening of a complete layout. Reopening
// never creates missing children or adopts directories with different ACLs.
[[nodiscard]] WorkspaceLayout create_workspace_layout(const std::filesystem::path& root);
[[nodiscard]] WorkspaceLayout open_workspace_layout(const std::filesystem::path& root);
}
