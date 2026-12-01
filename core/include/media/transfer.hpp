#pragma once
#include "media/file_reader.hpp"

namespace media {
enum class TransferKind { copy, relocate };
enum class TransferState { original, staging_present, matching_copy, relocated, conflict, invalid_journal };
enum class TransferCheckpoint { intent_flushed, block_written, staging_verified, published };
using TransferHook = void (*)(TransferCheckpoint, std::uint64_t);

struct TransferPlan {
    TransferKind kind;
    std::filesystem::path source;
    std::filesystem::path destination;
    std::filesystem::path staging;
    std::filesystem::path journal;
    Fingerprint fingerprint;
};

// Internal Windows API for ordinary files on fixed local NTFS volumes.
// Copy never removes the source; relocation requires the same volume.
// The destination directory must exist. The manifest and staging names must
// be absent. No automatic cleanup, replay, or permanent deletion is provided.
[[nodiscard]] TransferPlan plan_transfer(TransferKind kind,
    const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::filesystem::path& journal, std::stop_token stop = {});
void execute_transfer(const TransferPlan& plan, std::stop_token stop = {}, TransferHook hook = nullptr);
// Matching copy is content evidence only, not proof of destination ownership.
[[nodiscard]] TransferState inspect_transfer(const std::filesystem::path& journal);
}
