#pragma once
#include <filesystem>
#include <string>

namespace media {
// A single-use request identifier issued by the trusted application after
// explicit approval. The expected digest is that of the encrypted journal.
// The receipt directory must be an existing app-owned private workspace.
enum class RecoveryAction { batch_apply, batch_undo, transfer_apply, transfer_undo };
struct RecoveryRequest {
    std::filesystem::path receipt_directory;
    std::string request_id;
    std::string expected_journal_sha256;
    RecoveryAction action;
};
enum class RecoveryReceiptState { missing, claimed, completed, invalid };
// A claimed receipt without completion is ambiguous, never automatic replay.
// Deletion or rollback of the trusted receipt store is outside this guarantee.
[[nodiscard]] RecoveryReceiptState inspect_recovery_receipt(
    const std::filesystem::path& directory,const std::string& request_id);
}
