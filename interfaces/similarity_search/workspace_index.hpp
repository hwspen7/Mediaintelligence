#pragma once
#include "system_security/private_workspace.hpp"
#include "similarity_search/fingerprint_cache.hpp"
#include "similarity_search/duplicates.hpp"
namespace media {
// The workspace configuration database is the application-level authority.
[[nodiscard]] SettingsSnapshot load_workspace_settings(const std::filesystem::path& workspace);
[[nodiscard]] SettingsSnapshot save_workspace_settings(const std::filesystem::path& workspace,
    const RuntimeSettings& value,std::uint64_t expected_generation);
[[nodiscard]] DuplicateReport workspace_exact_duplicates(const std::filesystem::path& workspace,
    const std::filesystem::path& library,std::stop_token stop={});
[[nodiscard]] ExternalDuplicateSummary workspace_external_duplicates(const std::filesystem::path& workspace,
    const std::filesystem::path& library,std::stop_token stop={});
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
