#pragma once
#include "storage_engine/file_reader.hpp"

namespace media {
struct RecoveryRequest;
struct MutationApproval;
struct EvidenceAnchor;
struct RecordedOperation;
enum class TransferKind { copy, relocate };
enum class TransferState { original, staging_present, matching_copy, relocated, conflict, invalid_journal };
enum class TransferGoal { apply, undo };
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
// be absent. No automatic cleanup or permanent deletion is provided.
[[nodiscard]] TransferPlan plan_transfer(TransferKind kind,
    const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::filesystem::path& journal, std::stop_token stop = {});
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void execute_transfer(const TransferPlan& plan, std::stop_token stop = {}, TransferHook hook = nullptr);
#endif
// Explicit same-volume relocation replay/undo. Copy replay is allowed only
// before staging starts; a partial or ambiguous copy is preserved for review.
// The intent must come from the trusted application journal directory.
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void recover_transfer(const std::filesystem::path& journal, TransferGoal goal,
    std::stop_token stop = {}, TransferHook hook = nullptr,const RecoveryRequest* request = nullptr);
#endif
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void recover_approved_transfer(const std::filesystem::path& journal,TransferGoal goal,
    const RecoveryRequest& request,std::stop_token stop={},TransferHook hook=nullptr);
#endif
// A quarantine is a same-volume relocation into an existing trusted directory.
// The caller supplies a unique destination and journal; undo uses recover_transfer.
[[nodiscard]] TransferPlan plan_quarantine(const std::filesystem::path& source,
    const std::filesystem::path& quarantine_directory, const std::filesystem::path& filename,
    const std::filesystem::path& journal, std::stop_token stop = {});
// Matching copy is content evidence only, not proof of destination ownership.
[[nodiscard]] TransferState inspect_transfer(const std::filesystem::path& journal);
[[nodiscard]] std::string transfer_plan_digest(const TransferPlan& plan);
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void execute_approved_transfer(const TransferPlan& plan,const MutationApproval& approval,
    std::stop_token stop={},TransferHook hook=nullptr);
#endif
[[nodiscard]] RecordedOperation execute_recorded_transfer(const TransferPlan& plan,
    const MutationApproval& approval,const EvidenceAnchor& expected,std::stop_token stop={},TransferHook hook=nullptr);
[[nodiscard]] RecordedOperation recover_recorded_transfer(const std::filesystem::path& journal,
    TransferGoal goal,const RecoveryRequest& request,const EvidenceAnchor& expected,
    std::stop_token stop={},TransferHook hook=nullptr);

}
