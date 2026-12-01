#pragma once
#include "media/private_workspace.hpp"
#include "media/fingerprint_cache.hpp"
namespace media {
struct WorkspaceIndexResult {
    std::filesystem::path database;
    IndexRefresh refresh;
    bool completion_recorded{};
};
// Only the private workspace is writable. Rebuild creates a new exclusive
// directory and never replaces, removes or repairs the old database.
[[nodiscard]] WorkspaceIndexResult refresh_workspace_index(
    const std::filesystem::path& workspace,const std::filesystem::path& library,
    std::stop_token stop={});
[[nodiscard]] WorkspaceIndexResult rebuild_workspace_index(
    const std::filesystem::path& workspace,const std::filesystem::path& library,
    const std::string& rebuild_id,std::stop_token stop={});
}
