#pragma once
#include "file_transactions/rename_plan.hpp"
#include <stop_token>

namespace media {
struct RecoveryRequest;
struct MutationApproval;
struct EvidenceAnchor;
struct RecordedOperation;
enum class BatchGoal { apply, undo };
enum class BatchState { original, staged_or_partial, applied, conflict, invalid_journal };
enum class BatchCheckpoint { intent_flushed, staged, published };
using BatchHook = void (*)(BatchCheckpoint, std::size_t);

struct BatchEntry {
    std::filesystem::path source;
    std::filesystem::path destination;
    std::filesystem::path staging;
    Fingerprint fingerprint;
};
struct BatchPlan {
    std::filesystem::path journal;
    std::vector<BatchEntry> entries;
    std::vector<ScanIssue> issues;
    [[nodiscard]] bool valid() const noexcept { return issues.empty() && !entries.empty(); }
};

// Restricted internal Windows NTFS API. One directory, at most 1024 files,
// unchanged extensions, no hardlinks, no case-only moves, no overwrites.
// The journal must be application-owned and trusted. Inspection is read-only.
// Recovery and undo are explicit operations; no automatic replay is performed.
[[nodiscard]] BatchPlan plan_batch_rename(const std::vector<RenameRequest>& requests,
    const std::filesystem::path& journal, std::stop_token stop = {});
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void execute_batch_rename(const BatchPlan& plan, std::stop_token stop = {},
    BatchHook hook = nullptr);
#endif
[[nodiscard]] BatchState inspect_batch_rename(const std::filesystem::path& journal);
// The optional request records single-use approval before mutation. The
// unrecorded overload remains an internal trusted recovery primitive.
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void recover_batch_rename(const std::filesystem::path& journal, BatchGoal goal,
    std::stop_token stop = {}, BatchHook hook = nullptr,const RecoveryRequest* request = nullptr);
#endif
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void recover_approved_batch_rename(const std::filesystem::path& journal,BatchGoal goal,
    const RecoveryRequest& request,std::stop_token stop={},BatchHook hook=nullptr);
#endif
[[nodiscard]] std::string batch_rename_plan_digest(const BatchPlan& plan);
#ifdef MEDIA_ENABLE_INTERNAL_MUTATION
void execute_approved_batch_rename(const BatchPlan& plan,const MutationApproval& approval,
    std::stop_token stop={},BatchHook hook=nullptr);
#endif
[[nodiscard]] RecordedOperation execute_recorded_batch_rename(const BatchPlan& plan,
    const MutationApproval& approval,const EvidenceAnchor& expected,std::stop_token stop={},BatchHook hook=nullptr);
[[nodiscard]] RecordedOperation recover_recorded_batch_rename(const std::filesystem::path& journal,
    BatchGoal goal,const RecoveryRequest& request,const EvidenceAnchor& expected,
    std::stop_token stop={},BatchHook hook=nullptr);

}
