#pragma once
#include "storage_engine/file_reader.hpp"
#include "storage_engine/inventory.hpp"

namespace media {
struct RenameRequest {
    std::filesystem::path source;
    std::filesystem::path filename;
};
struct RenameEntry {
    std::filesystem::path source;
    std::filesystem::path destination;
    FileIdentity identity;
};
struct RenamePlan {
    std::vector<RenameEntry> entries;
    std::vector<ScanIssue> issues;
    [[nodiscard]] bool valid() const noexcept { return issues.empty(); }
};
// Preview only. Existing targets, including cycles, are rejected until a recoverable
// executor is implemented. Nothing is modified or reserved by this function.
[[nodiscard]] RenamePlan plan_renames(const std::vector<RenameRequest>& requests);
[[nodiscard]] bool valid_windows_filename(const std::filesystem::path& filename);
}
