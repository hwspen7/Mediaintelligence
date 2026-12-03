#include "file_transactions/transfer.hpp"
#include "file_transactions/batch_rename.hpp"
#include "file_transactions/recovery_request.hpp"
#include <type_traits>
static_assert(std::is_same_v<decltype(&media::execute_recorded_transfer),
    media::RecordedOperation(*)(const media::TransferPlan&,const media::MutationApproval&,
        const media::EvidenceAnchor&,std::stop_token,media::TransferHook)>);
int main(){
    // Link against the release core, but never mutate any files.
    return 0;
}
