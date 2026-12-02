#pragma once
#include <filesystem>
#include <cstdint>
#include <string>
#include <vector>

namespace media {
// A single-use request identifier issued by the trusted application after
// explicit approval. The expected digest is that of the encrypted journal.
// The receipt directory must be an existing app-owned private workspace.
enum class RecoveryAction { batch_apply, batch_undo, transfer_apply, transfer_undo, batch_execute, transfer_copy, transfer_relocate };
struct RecoveryRequest {
    std::filesystem::path receipt_directory;
    std::string request_id;
    std::string expected_journal_sha256;
    RecoveryAction action;
};
// Explicit trusted-application approval of a canonical initial plan, not a
// security token against arbitrary code running as the current user.
struct MutationApproval {
    std::filesystem::path receipt_directory;
    std::string request_id,expected_plan_sha256;
    RecoveryAction action;
};
enum class RecoveryReceiptState { missing, claimed, completed, invalid };
// A claimed receipt without completion is ambiguous, never automatic replay.
// Deletion or rollback of the trusted receipt store is outside this guarantee.
[[nodiscard]] RecoveryReceiptState inspect_recovery_receipt(
    const std::filesystem::path& directory,const std::string& request_id);
struct OperationEvidence {
    RecoveryReceiptState state=RecoveryReceiptState::invalid;
    std::string request_id,digest,action;
    std::filesystem::path journal;
};
// Validate the path-bound DPAPI receipt and its completion pair, and expose
// the exact approved digest/action. No claim of rollback-resistant history.
[[nodiscard]] OperationEvidence inspect_operation_evidence(
    const std::filesystem::path& directory,const std::string& request_id);
struct EvidenceAnchor {
    std::uint64_t count{};
    std::string tip=std::string(64,'0');
    bool operator==(const EvidenceAnchor&) const = default;
};
// Append a completed receipt to an exclusive, authenticated chain record.
// The caller must retain the returned anchor independently of the receipt
// directory. No rollback claim is made without an independently trusted tip.
[[nodiscard]] EvidenceAnchor append_operation_evidence(const std::filesystem::path& directory,
    const EvidenceAnchor& expected,const std::string& request_id);
void verify_operation_chain(const std::filesystem::path& directory,const EvidenceAnchor& expected);
// Completed, authenticated receipts not enrolled in the anchored prefix.
// Invalid or orphaned completion records are rejected, not silently ignored.
// Claimed-only receipts are ambiguous and must be handled by journal recovery.
[[nodiscard]] std::vector<OperationEvidence> pending_operation_evidence(
    const std::filesystem::path& directory,const EvidenceAnchor& expected);
// Reconcile precisely one already-written history record whose returned
// anchor was not persisted. Requires the known previous anchor and exact
// approved receipt identity; does not repeat the media mutation.
[[nodiscard]] EvidenceAnchor reconcile_operation_tail(const std::filesystem::path& directory,
    const EvidenceAnchor& previous,const std::string& request_id);
// A completed operation and a completed history append are distinct states.
// Never retry the file mutation when the receipt exists but enrollment fails.
// Startup inspection under the mutation gate. A claimed receipt never
// authorizes automatic replay. A verified anchor is supplied independently.
struct RecoveryInventory {
    std::vector<OperationEvidence> unresolved_claims;
    std::vector<OperationEvidence> pending_enrollment;
    std::size_t anchored_count{};
    [[nodiscard]] bool requires_review() const noexcept{
        return !unresolved_claims.empty()||!pending_enrollment.empty();
    }
};
[[nodiscard]] RecoveryInventory inspect_recovery_inventory(const std::filesystem::path& directory,
    const EvidenceAnchor& expected);
struct RecordedOperation {
    bool enrolled{};
    EvidenceAnchor anchor;
    std::string enrollment_error;
};
}
