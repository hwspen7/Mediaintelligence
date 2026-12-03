#include "file_transactions/transfer.hpp"
#include "file_transactions/batch_rename.hpp"
#include "file_transactions/recovery_request.hpp"
#include "system_security/private_workspace.hpp"
#include "system_security/path_policy.hpp"
#include <charconv>
#include <iostream>
#include <stdexcept>
namespace fs=std::filesystem;
namespace {
std::string ascii(const fs::path& value){return value.string();}
bool hex(const std::string& s,std::size_t size){
    return s.size()==size&&s.find_first_not_of("0123456789abcdef")==std::string::npos;
}
std::uint64_t integer(const fs::path& p){
    const auto s=ascii(p);std::uint64_t n{};
    const auto r=std::from_chars(s.data(),s.data()+s.size(),n);
    if(r.ec!=std::errc{}||r.ptr!=s.data()+s.size())throw std::invalid_argument("Invalid anchor count");
    return n;
}
std::string digest(std::string s){return media::sha256_bytes(std::as_writable_bytes(std::span(s)));}
std::string utf8(const fs::path& p){
    const auto s=p.generic_u8string();return {reinterpret_cast<const char*>(s.data()),s.size()};
}
std::string identity_text(const media::FileIdentity& id){
    std::string s=std::to_string(id.volume)+":";
    constexpr char chars[]="0123456789abcdef";
    for(auto b:id.object){s+=chars[b>>4];s+=chars[b&15];}
    return s+":"+std::to_string(id.size)+":"+std::to_string(id.modified)+":"+
        std::to_string(id.modified_fraction)+":"+std::to_string(id.changed)+":"+std::to_string(id.changed_fraction);
}
struct Preview {
    media::TransferPlan plan;
    media::Fingerprint keeper;
    fs::path keeper_path;
    std::string plan_sha,approval;
    bool exact{};
};
Preview preview(const fs::path& source,const fs::path& keeper,const fs::path& archive,
    const std::string& id,const std::string& mode){
    if(!hex(id,32)||(mode!="exact"&&mode!="visual-review"))throw std::invalid_argument("Invalid request ID or mode");
    media::verify_private_workspace(archive);
    const auto keep=media::checked_absolute_path(keeper);
    media::require_real_directory_chain(keep.parent_path());
    const auto src=media::checked_absolute_path(source);
    const auto kept=media::fingerprint(keep);
    auto filename=fs::path(id);filename+=src.extension();
    const auto plan=media::plan_quarantine(src,archive,filename,
        archive/(id+".media-transfer"));
    if(plan.fingerprint.identity.same_object(kept.identity)||fs::equivalent(keep.parent_path(),archive))
        throw std::runtime_error("Keeper must be a distinct file outside quarantine");
    const bool exact=plan.fingerprint.sha256==kept.sha256&&
        media::equal_contents(src,plan.fingerprint.identity,keep,kept.identity);
    if(mode=="exact"&&!exact)throw std::runtime_error("Exact duplicate verification failed");
    const auto plan_sha=media::transfer_plan_digest(plan);
    const auto approval=digest("MEDIA_ARCHIVE_REVIEW_V1\n"+id+"\n"+mode+"\n"+plan_sha+"\n"+
        utf8(keep)+"\n"+kept.sha256+"\n"+identity_text(kept.identity));
    return {plan,kept,keep,plan_sha,approval,exact};
}
const char* receipt_state(media::RecoveryReceiptState state){
    switch(state){
        case media::RecoveryReceiptState::missing:return "missing";
        case media::RecoveryReceiptState::claimed:return "claimed";
        case media::RecoveryReceiptState::completed:return "completed";
        default:return "invalid";
    }
}
const char* transfer_state(media::TransferState state){
    switch(state){
        case media::TransferState::original:return "original";
        case media::TransferState::staging_present:return "staging_present";
        case media::TransferState::matching_copy:return "matching_copy";
        case media::TransferState::relocated:return "relocated";
        case media::TransferState::conflict:return "conflict";
        default:return "invalid_journal";
    }
}
void result(const media::RecordedOperation& r){
    std::cout<<"{\"enrolled\":"<<(r.enrolled?"true":"false")<<",\"anchor_count\":"<<r.anchor.count
        <<",\"anchor_tip\":\""<<r.anchor.tip<<"\"}\n";
    if(!r.enrolled)throw std::runtime_error("Mutation receipt requires reconciliation; do not retry mutation");
}
}
int wmain(int argc,wchar_t** argv){
    try{
        if(argc<2)throw std::invalid_argument("Expected init, preview, apply or undo");
        const fs::path command=argv[1];
        if(command=="init"&&argc==3){
            static_cast<void>(media::create_private_workspace(argv[2]));return 0;
        }
        if(command=="rename-preview"||command=="rename-apply"){
            const bool apply=command=="rename-apply";
            const int first=apply?7:4;
            if(argc<first+2||(argc-first)%2||(argc-first)/2>64)throw std::invalid_argument("Expected 1 to 64 source/name pairs");
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto id=ascii(argv[3]);
            if(!hex(id,32))throw std::invalid_argument("Invalid rename request ID");
            std::vector<media::RenameRequest> requests;
            for(int i=first;i<argc;i+=2)requests.push_back({media::checked_absolute_path(argv[i]),fs::path(argv[i+1])});
            const auto journal=requests.front().source.parent_path()/(id+".media-batch");
            const auto plan=media::plan_batch_rename(requests,journal);
            if(!plan.valid())throw std::runtime_error(plan.issues.empty()?"Invalid rename plan":plan.issues.front().message);
            const auto sha=media::batch_rename_plan_digest(plan);
            if(!apply){
                std::cout<<"{\"approval_sha256\":\""<<sha<<"\",\"files\":"<<plan.entries.size()
                    <<",\"mutation_authorized\":false}\n";return 0;
            }
            const media::EvidenceAnchor anchor{integer(argv[5]),ascii(argv[6])};
            if(!hex(anchor.tip,64)||ascii(argv[4])!=sha)throw std::runtime_error("Stale rename approval");
            result(media::execute_recorded_batch_rename(plan,
                {layout.receipts,id,sha,media::RecoveryAction::batch_execute},anchor));return 0;
        }
        if((command=="rename-undo-preview"&&argc==5)||(command=="rename-undo"&&argc==8)){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto id=ascii(argv[4]);
            if(!hex(id,32)||!hex(ascii(argv[3]),32))throw std::invalid_argument("Invalid rename undo ID");
            const auto evidence=media::inspect_operation_evidence(layout.receipts,ascii(argv[3]));
            if(evidence.state!=media::RecoveryReceiptState::completed||evidence.action!="batch-execute"||
               media::inspect_batch_rename(evidence.journal)!=media::BatchState::applied)
                throw std::runtime_error("No completed rename batch to undo");
            const auto sha=media::fingerprint(evidence.journal).sha256;
            if(command=="rename-undo-preview"){
                std::cout<<"{\"journal_sha256\":\""<<sha<<"\",\"mutation_authorized\":false}\n";return 0;
            }
            const media::EvidenceAnchor anchor{integer(argv[6]),ascii(argv[7])};
            if(!hex(anchor.tip,64)||ascii(argv[5])!=sha)throw std::runtime_error("Stale rename undo approval");
            result(media::recover_recorded_batch_rename(evidence.journal,media::BatchGoal::undo,
                {layout.receipts,id,sha,media::RecoveryAction::batch_undo},anchor));return 0;
        }
        if((command=="copy-preview"&&argc==6)||(command=="copy-apply"&&argc==9)){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto source=media::checked_absolute_path(argv[3]),destination=media::checked_absolute_path(argv[4]);
            const auto id=ascii(argv[5]);
            if(!hex(id,32))throw std::invalid_argument("Invalid copy request");
            media::verify_private_workspace(destination.parent_path());
            const auto plan=media::plan_transfer(media::TransferKind::copy,source,destination,
                destination.parent_path()/(id+".media-transfer"));
            const auto plan_sha=media::transfer_plan_digest(plan);
            if(command=="copy-preview"){
                std::cout<<"{\"approval_sha256\":\""<<plan_sha<<"\",\"source_sha256\":\""<<plan.fingerprint.sha256
                    <<"\",\"bytes\":"<<plan.fingerprint.identity.size<<",\"mutation_authorized\":false}\n";return 0;
            }
            const media::EvidenceAnchor anchor{integer(argv[7]),ascii(argv[8])};
            if(!hex(anchor.tip,64)||ascii(argv[6])!=plan_sha)throw std::runtime_error("Stale copy approval");
            result(media::execute_recorded_transfer(plan,
                {layout.receipts,id,plan_sha,media::RecoveryAction::transfer_copy},anchor));
            return 0;
        }
        if(command=="operation-status"&&argc==6){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto id=ascii(argv[3]);const media::EvidenceAnchor anchor{integer(argv[4]),ascii(argv[5])};
            if(!hex(id,32)||!hex(anchor.tip,64))throw std::invalid_argument("Invalid status request");
            const auto e=media::inspect_operation_evidence(layout.receipts,id);
            const auto pending=media::inspect_recovery_inventory(layout.receipts,anchor);
            const auto contains=[&](const auto& list){
                for(const auto& row:list)if(row.request_id==id)return true;
                return false;
            };
            std::cout<<"{\"receipt\":\""<<receipt_state(e.state)<<"\",\"transfer\":\""
                <<(e.journal.empty()?"unknown":transfer_state(media::inspect_transfer(e.journal)))
                <<"\",\"pending_enrollment\":"<<(contains(pending.pending_enrollment)?"true":"false")
                <<",\"unresolved_claim\":"<<(contains(pending.unresolved_claims)?"true":"false")
                <<",\"requires_review\":"<<(pending.requires_review()?"true":"false")
                <<",\"mutation_authorized\":false}\n";return 0;
        }
        if((command=="enroll-preview"&&argc==6)||(command=="enroll-pending"&&argc==7)){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto id=ascii(argv[3]);const media::EvidenceAnchor previous{integer(argv[4]),ascii(argv[5])};
            if(!hex(id,32)||!hex(previous.tip,64))throw std::invalid_argument("Invalid enrollment request");
            const auto pending=media::pending_operation_evidence(layout.receipts,previous);
            const media::OperationEvidence* selected=nullptr;
            for(const auto& row:pending)if(row.request_id==id)selected=&row;
            if(!selected||selected->state!=media::RecoveryReceiptState::completed)
                throw std::runtime_error("No authenticated completed pending receipt");
            const auto sha=media::fingerprint(selected->journal).sha256;
            const auto state=media::inspect_transfer(selected->journal);
            if((selected->action=="transfer-copy"&&state!=media::TransferState::matching_copy)||
               (selected->action=="transfer-relocate"&&state!=media::TransferState::relocated)||
               (selected->action=="transfer-undo"&&state!=media::TransferState::original)||
               (selected->action!="transfer-copy"&&selected->action!="transfer-relocate"&&selected->action!="transfer-undo"))
                throw std::runtime_error("Pending receipt state requires manual reconciliation");
            const auto approval=digest("MEDIA_PENDING_ENROLL_V1\n"+id+"\n"+sha+"\n"+selected->digest+"\n"+
                std::to_string(previous.count)+"\n"+previous.tip);
            if(command=="enroll-preview"){
                std::cout<<"{\"approval_sha256\":\""<<approval<<"\",\"mutation_authorized\":false}\n";return 0;
            }
            if(ascii(argv[6])!=approval)throw std::runtime_error("Pending enrollment approval mismatch");
            const auto next=media::append_operation_evidence(layout.receipts,previous,id);
            std::cout<<"{\"anchor_count\":"<<next.count<<",\"anchor_tip\":\""<<next.tip<<"\",\"mutation_authorized\":false}\n";return 0;
        }
        if(command=="reconcile-tail"&&argc==6){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto id=ascii(argv[3]);const media::EvidenceAnchor previous{integer(argv[4]),ascii(argv[5])};
            if(!hex(id,32)||!hex(previous.tip,64))throw std::invalid_argument("Invalid reconciliation request");
            const auto next=media::reconcile_operation_tail(layout.receipts,previous,id);
            std::cout<<"{\"anchor_count\":"<<next.count<<",\"anchor_tip\":\""<<next.tip<<"\",\"mutation_authorized\":false}\n";return 0;
        }
        if(command=="copy-status"&&argc==4){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto e=media::inspect_operation_evidence(layout.receipts,ascii(argv[3]));
            if(e.state!=media::RecoveryReceiptState::completed||e.action!="transfer-copy"||
               media::inspect_transfer(e.journal)!=media::TransferState::matching_copy)
                throw std::runtime_error("Copy is not independently verified or requires reconciliation");
            std::cout<<"{\"matching_copy\":true,\"mutation_authorized\":false}\n";return 0;
        }
        if((command=="preview"&&argc==8)||(command=="apply"&&argc==11)){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto id=ascii(argv[6]),mode=ascii(argv[7]);
            const auto p=preview(argv[3],argv[4],media::checked_absolute_path(argv[5]),id,mode);
            if(command=="preview"){
                std::cout<<"{\"approval_sha256\":\""<<p.approval<<"\",\"source_sha256\":\""<<p.plan.fingerprint.sha256
                    <<"\",\"keeper_sha256\":\""<<p.keeper.sha256<<"\",\"exact\":"<<(p.exact?"true":"false")
                    <<",\"mutation_authorized\":false}\n";return 0;
            }
            const media::EvidenceAnchor anchor{integer(argv[9]),ascii(argv[10])};
            if(!hex(anchor.tip,64)||ascii(argv[8])!=p.approval)
                throw std::runtime_error("Approval does not match current exact plan and keeper");
            // The caller must explicitly approve this digest and retain the
            // anchor independently. No report or similarity score is authority.
            const media::FileReader held_keeper(p.keeper_path);
            if(held_keeper.identity()!=p.keeper.identity||media::fingerprint(p.keeper_path).sha256!=p.keeper.sha256||
               held_keeper.identity()!=p.keeper.identity)
                throw std::runtime_error("Keeper changed after preview");
            result(media::execute_recorded_transfer(p.plan,
                {layout.receipts,id,p.plan_sha,media::RecoveryAction::transfer_relocate},anchor));
            return 0;
        }
        if(command=="undo-preview"&&argc==5){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto evidence=media::inspect_operation_evidence(layout.receipts,ascii(argv[3]));
            if(evidence.state!=media::RecoveryReceiptState::completed||evidence.action!="transfer-relocate"||
               media::inspect_transfer(evidence.journal)!=media::TransferState::relocated)
                throw std::runtime_error("No completed relocation to undo");
            const auto id=ascii(argv[4]);if(!hex(id,32))throw std::invalid_argument("Invalid undo request");
            const auto sha=media::fingerprint(evidence.journal).sha256;
            std::cout<<"{\"journal_sha256\":\""<<sha<<"\",\"mutation_authorized\":false}\n";return 0;
        }
        if(command=="undo"&&argc==8){
            const auto layout=media::open_workspace_layout(argv[2]);
            const auto evidence=media::inspect_operation_evidence(layout.receipts,ascii(argv[3]));
            if(evidence.state!=media::RecoveryReceiptState::completed||evidence.action!="transfer-relocate")
                throw std::runtime_error("No completed relocation receipt");
            const auto id=ascii(argv[4]),sha=ascii(argv[5]);
            const media::EvidenceAnchor anchor{integer(argv[6]),ascii(argv[7])};
            if(!hex(id,32)||!hex(sha,64)||!hex(anchor.tip,64)||
               media::fingerprint(evidence.journal).sha256!=sha||
               media::inspect_transfer(evidence.journal)!=media::TransferState::relocated)
                throw std::runtime_error("Undo evidence changed");
            result(media::recover_recorded_transfer(evidence.journal,media::TransferGoal::undo,
                {layout.receipts,id,sha,media::RecoveryAction::transfer_undo},anchor));return 0;
        }
        throw std::invalid_argument("Usage: init archive | preview workspace source keeper archive id exact|visual-review | apply same-args approval-sha anchor-count anchor-tip | undo-preview workspace apply-id undo-id | undo workspace apply-id undo-id journal-sha anchor-count anchor-tip");
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
