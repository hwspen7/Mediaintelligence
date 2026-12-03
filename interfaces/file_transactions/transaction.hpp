#pragma once
#include "file_transactions/rename_plan.hpp"

namespace media {
enum class RenameState { not_applied, applied, conflict, invalid_journal };
enum class RenameCheckpoint { intent_flushed, file_renamed };
using RenameHook = void (*)(RenameCheckpoint);

// Restricted Windows-only primitive: one existing regular file, same-directory
// destination, local NTFS, no replacement, no hardlinks. Not exposed by the CLI.
// The immutable intent is flushed before the namespace change. A hook is provided
// for process interruption tests; recovery inspection never modifies any file.
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void execute_journaled_rename(const RenameEntry& entry,
    const std::filesystem::path& journal, RenameHook hook = nullptr);
#endif
[[nodiscard]] RenameState inspect_rename_journal(const std::filesystem::path& journal);
}
