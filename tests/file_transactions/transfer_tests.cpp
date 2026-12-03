#include "file_transactions/transfer.hpp"
#include "system_security/io_faults.hpp"
#include "file_transactions/recovery_request.hpp"
#include "system_security/private_workspace.hpp"
#include "system_security/mutation_gate.hpp"
#include <algorithm>
#include <array>
#include <string_view>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template<class F> void must_fail(F task) {
    bool failed = false;
    try { task(); } catch (const std::exception&) { failed = true; }
    require(failed, "Unsafe transfer succeeded");
}
#ifdef _WIN32
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto p = fs::temp_directory_path() /
                ("media-transfer-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Cannot create test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
void setup(const fs::path& root, const std::string& data) {
    fs::create_directories(root / "library");
    fs::create_directory(root / "archive");
    write(root / "library" / "source.jpg", data);
}
media::TransferPlan plan(const fs::path& root, media::TransferKind kind) {
    return media::plan_transfer(kind, root / "library" / "source.jpg",
        root / "archive" / "target.jpg", root / "archive" / "operation.media-transfer");
}
void verify_copy(const media::TransferPlan& p) {
    require(fs::exists(p.source) && fs::exists(p.destination) && !fs::exists(p.staging),
            "Copy path postcondition failed");
    const auto a = media::fingerprint(p.source), b = media::fingerprint(p.destination);
    require(a.identity == p.fingerprint.identity && a.sha256 == p.fingerprint.sha256,
            "Source modified");
    require(!a.identity.same_object(b.identity) && a.sha256 == b.sha256 &&
            a.identity.modified == b.identity.modified, "Copied content or timestamp mismatch");
    require(media::inspect_transfer(p.journal) == media::TransferState::matching_copy,
            "Copy inspection mismatch");
}
void stop_intent(media::TransferCheckpoint p, std::uint64_t) {
    if (p == media::TransferCheckpoint::intent_flushed) std::_Exit(81);
}
void stop_block(media::TransferCheckpoint p, std::uint64_t) {
    if (p == media::TransferCheckpoint::block_written) std::_Exit(82);
}
void stop_verified(media::TransferCheckpoint p, std::uint64_t) {
    if (p == media::TransferCheckpoint::staging_verified) std::_Exit(83);
}
void stop_published(media::TransferCheckpoint p, std::uint64_t) {
    if (p == media::TransferCheckpoint::published) std::_Exit(84);
}
DWORD child(const fs::path& exe, const fs::path& root, const wchar_t* mode,const fs::path& target={}) {
    std::wstring command = L"\"" + exe.native() + L"\" " + mode + L" \"" + root.native() + L"\"";
    if(!target.empty())command+=L" \""+target.native()+L"\"";
    STARTUPINFOW info{};
    info.cb = sizeof(info);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &info, &process))
        throw std::runtime_error("CreateProcess failed");
    CloseHandle(process.hThread);
    if (WaitForSingleObject(process.hProcess, 20000) != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, 99);
        WaitForSingleObject(process.hProcess, INFINITE);
        CloseHandle(process.hProcess);
        throw std::runtime_error("Child timed out");
    }
    DWORD code{};
    const auto ok = GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    require(ok != FALSE, "GetExitCodeProcess failed");
    return code;
}
void interruption(const fs::path& exe, const fs::path& root, const wchar_t* mode,
                  DWORD code, media::TransferState expected) {
    setup(root, std::string(900000, 'x'));
    const auto p = plan(root, media::TransferKind::copy);
    require(child(exe, root, mode) == code, "Child missed checkpoint");
    require(media::inspect_transfer(p.journal) == expected, "Interrupted copy state mismatch");
    require(media::fingerprint(p.source).sha256 == p.fingerprint.sha256, "Interrupted copy lost source");
    if (expected == media::TransferState::matching_copy) verify_copy(p);
    else require(!fs::exists(p.destination), "Unverified copy published");
}
fs::path external_destination;
void late_collision(media::TransferCheckpoint p, std::uint64_t) {
    if (p == media::TransferCheckpoint::staging_verified) write(external_destination, "external");
}
void io_failure(media::TransferCheckpoint p, std::uint64_t) {
    if (p == media::TransferCheckpoint::block_written)
        throw std::runtime_error("Injected I/O failure");
}
void conflicts(const fs::path& root) {
    setup(root, std::string(600000, 'a'));
    const auto p = plan(root, media::TransferKind::copy);
    write(p.destination, "existing");
    const auto hash = media::fingerprint(p.destination).sha256;
    must_fail([&] { media::execute_transfer(p); });
    require(media::fingerprint(p.destination).sha256 == hash && !fs::exists(p.journal),
            "Destination conflict caused a change");
    fs::remove(p.destination);
    write(p.staging, "existing staging file");
    must_fail([&] { media::execute_transfer(p); });
    require(!fs::exists(p.journal), "Staging collision created journal");
    fs::remove(p.staging);
    std::stop_source stop;
    stop.request_stop();
    must_fail([&] { media::execute_transfer(p, stop.get_token()); });
    require(!fs::exists(p.journal), "Cancelled transfer created journal");
    external_destination = p.destination;
    must_fail([&] { media::execute_transfer(p, {}, late_collision); });
    require(media::fingerprint(p.source).sha256 == p.fingerprint.sha256 &&
            fs::exists(p.staging) && fs::exists(p.destination), "Late collision lost data");
    require(media::inspect_transfer(p.journal) == media::TransferState::conflict,
            "Late collision not recognized");
    require(media::fingerprint(p.destination).identity.size == 8, "External file overwritten");
}
#endif
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    try {
        if(argc==4&&std::wstring_view(argv[1])==L"cross-volume"){
            const auto source_root=media::create_private_workspace(argv[2]);
            const auto target_root=media::create_private_workspace(argv[3]);
            const auto executable=fs::absolute(argv[0]);
            const std::array<const wchar_t*,4> modes{L"intent",L"block",L"verified",L"published"};
            const std::array<media::TransferState,4> states{media::TransferState::original,media::TransferState::staging_present,
                media::TransferState::staging_present,media::TransferState::matching_copy};
            for(std::size_t i=0;i<modes.size();++i){
                const auto src=media::create_private_workspace(source_root/std::to_string(i));
                const auto dst=media::create_private_workspace(target_root/std::to_string(i));
                write(src/"source.jpg",std::string(900000,'x'));
                const auto transfer=media::plan_transfer(media::TransferKind::copy,src/"source.jpg",
                    dst/"target.jpg",dst/"operation.media-transfer");
                require(child(executable,src,modes[i],dst)==81u+static_cast<DWORD>(i),"Cross-volume checkpoint not reached");
                require(media::inspect_transfer(transfer.journal)==states[i]&&
                    media::fingerprint(transfer.source).sha256==transfer.fingerprint.sha256,"Cross-volume source or journal state incorrect");
                if(i==3){
                    verify_copy(transfer);
                    require(media::fingerprint(transfer.destination).identity.volume!=transfer.fingerprint.identity.volume,
                        "Not a real cross-volume copy");
                }else require(!fs::exists(transfer.destination),"Unverified cross-volume copy published");
            }
            std::cout<<"{\"passed\":true,\"different_volumes\":true,\"process_death_checkpoints\":4,\"originals_preserved\":true}\n";
            return 0;
        }
        if (argc == 3||argc==4) {
            const auto p = argc==3?plan(fs::path(argv[2]), media::TransferKind::copy):
                media::plan_transfer(media::TransferKind::copy,fs::path(argv[2])/"source.jpg",
                    fs::path(argv[3])/"target.jpg",fs::path(argv[3])/"operation.media-transfer");
            const std::wstring mode(argv[1]);
            if (mode == L"intent") media::execute_transfer(p, {}, stop_intent);
            else if (mode == L"block") media::execute_transfer(p, {}, stop_block);
            else if (mode == L"verified") media::execute_transfer(p, {}, stop_verified);
            else if (mode == L"published") media::execute_transfer(p, {}, stop_published);
            else return 2;
            return 3;
        }
        Sandbox sandbox;
        const auto root = sandbox.path / "normal";
        setup(root, std::string(900000, 'a'));
        const auto p = plan(root, media::TransferKind::copy);
        {
            const auto held = media::shared_mutation_gate().acquire();
            must_fail([&] { media::execute_transfer(p); });
            require(!fs::exists(p.journal) && !fs::exists(p.destination),
                    "Competing transaction mutated filesystem");
        }
        const auto approval_dir=media::create_private_workspace(sandbox.path/"approvals");
        const auto digest=media::transfer_plan_digest(p);
        media::MutationApproval approval{approval_dir,std::string(32,'d'),digest,media::RecoveryAction::transfer_copy};
        auto wrong=approval;wrong.action=media::RecoveryAction::transfer_relocate;
        must_fail([&]{media::execute_approved_transfer(p,wrong);});
        wrong=approval;wrong.expected_plan_sha256=std::string(64,'0');
        must_fail([&]{media::execute_approved_transfer(p,wrong);});
        require(!fs::exists(p.journal)&&media::inspect_recovery_receipt(approval_dir,approval.request_id)==
                media::RecoveryReceiptState::missing,"Invalid approval changed state");
        const media::EvidenceAnchor genesis;
        auto invalid_anchor=genesis;invalid_anchor.tip=std::string(64,'f');
        must_fail([&]{static_cast<void>(media::execute_recorded_transfer(p,approval,invalid_anchor));});
        require(!fs::exists(p.journal)&&!fs::exists(p.destination),"Invalid history anchor allowed mutation");
        const auto recorded=media::execute_recorded_transfer(p,approval,genesis);
        require(recorded.enrolled&&recorded.enrollment_error.empty(),"Automatic history enrollment failed");
        const auto evidence=media::inspect_operation_evidence(approval_dir,approval.request_id);
        require(evidence.state==media::RecoveryReceiptState::completed&&evidence.digest==digest&&
            evidence.action=="transfer-copy"&&evidence.journal==p.journal,"Approval evidence mismatch");
        must_fail([&]{media::execute_approved_transfer(p,approval);});
        verify_copy(p);
        const auto anchor=recorded.anchor;
        require(media::pending_operation_evidence(approval_dir,anchor).empty(),"Enrolled receipt reported pending");
        const auto inventory=media::inspect_recovery_inventory(approval_dir,anchor);
        require(inventory.anchored_count==1&&!inventory.requires_review(),"Enrolled inventory mismatch");
        require(media::reconcile_operation_tail(approval_dir,genesis,approval.request_id)==anchor,"Lost anchor reconciliation failed");
        must_fail([&]{static_cast<void>(media::reconcile_operation_tail(approval_dir,genesis,std::string(32,'e')));});
        require(anchor.count==1&&anchor.tip!=genesis.tip,"Evidence anchor did not advance");
        media::verify_operation_chain(approval_dir,anchor);
        must_fail([&]{media::verify_operation_chain(approval_dir,genesis);});
        must_fail([&]{static_cast<void>(media::append_operation_evidence(approval_dir,anchor,approval.request_id));});
        auto wrong_tip=anchor;wrong_tip.tip=std::string(64,'f');
        must_fail([&]{media::verify_operation_chain(approval_dir,wrong_tip);});
        const auto record=approval_dir/"history-1.media-evidence";
        const auto saved_record=approval_dir/"saved-record";
        fs::rename(record,saved_record);
        must_fail([&]{media::verify_operation_chain(approval_dir,anchor);});
        fs::rename(saved_record,record);
        media::verify_operation_chain(approval_dir,anchor);
        const auto pending_dir=sandbox.path/"pending-transfer";
        setup(pending_dir,"pending history");
        const auto pending_plan=plan(pending_dir,media::TransferKind::copy);
        const media::MutationApproval pending_approval{approval_dir,std::string(32,'e'),
            media::transfer_plan_digest(pending_plan),media::RecoveryAction::transfer_copy};
        media::execute_approved_transfer(pending_plan,pending_approval);
        const auto pending=media::pending_operation_evidence(approval_dir,anchor);
        require(pending.size()==1&&pending.front().request_id==pending_approval.request_id,"Pending receipt not discovered");
        const auto pending_inventory=media::inspect_recovery_inventory(approval_dir,anchor);
        require(pending_inventory.requires_review()&&pending_inventory.pending_enrollment.size()==1&&
            pending_inventory.unresolved_claims.empty(),"Pending recovery inventory mismatch");
        const auto blocked_dir=sandbox.path/"blocked-transfer";
        setup(blocked_dir,"blocked history");
        const auto blocked_plan=plan(blocked_dir,media::TransferKind::copy);
        const media::MutationApproval blocked_approval{approval_dir,std::string(32,'f'),
            media::transfer_plan_digest(blocked_plan),media::RecoveryAction::transfer_copy};
        must_fail([&]{static_cast<void>(media::execute_recorded_transfer(blocked_plan,blocked_approval,anchor));});
        require(!fs::exists(blocked_plan.journal)&&!fs::exists(blocked_plan.destination),"Unreconciled receipt allowed mutation");
        const auto repaired=media::append_operation_evidence(approval_dir,anchor,pending_approval.request_id);
        require(media::pending_operation_evidence(approval_dir,repaired).empty(),"Reconciliation did not clear pending receipt");
        const auto next=media::execute_recorded_transfer(blocked_plan,blocked_approval,repaired);
        require(next.enrolled&&next.anchor.count==3,"Recorded mutation did not resume");
        using media::testing::IoFault;
        using media::testing::ScopedIoFault;
        for(const auto mode:{IoFault::short_write,IoFault::write_error}){
            const auto directory=sandbox.path/(mode==IoFault::short_write?"short-write":"write-error");
            setup(directory,std::string(600000,'w'));
            const auto attempted=plan(directory,media::TransferKind::copy);
            {
                ScopedIoFault fault({mode,2,7});
                must_fail([&]{media::execute_transfer(attempted);});
            }
            require(!fs::exists(attempted.destination)&&fs::exists(attempted.staging)&&
                media::fingerprint(attempted.source).sha256==attempted.fingerprint.sha256&&
                media::inspect_transfer(attempted.journal)==media::TransferState::staging_present,
                "Injected native write failure published or lost data");
        }
        const auto attributes = sandbox.path / "attributes";
        setup(attributes,"attributes");
        const auto attr_source=attributes/"library"/"source.jpg";
        require(SetFileAttributesW(attr_source.c_str(),FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_ARCHIVE)!=FALSE,
                "Set fixture attributes failed");
        const auto attr=plan(attributes,media::TransferKind::copy);
        media::execute_transfer(attr);
        verify_copy(attr);
        require(GetFileAttributesW(attr.destination.c_str())==GetFileAttributesW(attr.source.c_str()),
                "Copy lost supported file attributes");
        const auto security=sandbox.path/"security";
        setup(security,"private bytes");
        const auto private_dir=media::create_private_workspace(security/"private");
        const auto secured=media::plan_transfer(media::TransferKind::copy,
            security/"library"/"source.jpg",private_dir/"target.jpg",private_dir/"security.media-transfer");
        must_fail([&]{media::execute_transfer(secured);});
        require(fs::exists(secured.source)&&!fs::exists(secured.destination),
                "Security mismatch published destination");
        const auto empty = sandbox.path / "empty";
        setup(empty, "");
        const auto e = plan(empty, media::TransferKind::copy);
        media::execute_transfer(e);
        verify_copy(e);
        const auto relocate = sandbox.path / "relocate";
        setup(relocate, "original");
        const auto m = plan(relocate, media::TransferKind::relocate);
        media::execute_transfer(m);
        require(!fs::exists(m.source) && fs::exists(m.destination) &&
                media::fingerprint(m.destination).identity.same_object(m.fingerprint.identity),
                "Relocation lost file identity");
        require(media::inspect_transfer(m.journal) == media::TransferState::relocated,
                "Relocation inspection mismatch");
        const auto exe = fs::absolute(argv[0]);
        interruption(exe, sandbox.path / "intent", L"intent", 81, media::TransferState::original);
        interruption(exe, sandbox.path / "block", L"block", 82, media::TransferState::staging_present);
        interruption(exe, sandbox.path / "verified", L"verified", 83, media::TransferState::staging_present);
        interruption(exe, sandbox.path / "published", L"published", 84, media::TransferState::matching_copy);
        // A pre-staging interruption is replayable from the durable intent.
        const auto retry = sandbox.path / "retry";
        setup(retry, std::string(900000, 'r'));
        const auto rp = plan(retry, media::TransferKind::copy);
        require(child(exe, retry, L"intent") == 81, "Copy replay checkpoint missed");
        media::recover_transfer(rp.journal, media::TransferGoal::apply);
        verify_copy(rp);
        must_fail([&] { media::recover_transfer(rp.journal, media::TransferGoal::undo); });
        const auto partial = sandbox.path / "partial-retry";
        setup(partial, std::string(900000, 'p'));
        const auto pp = plan(partial, media::TransferKind::copy);
        require(child(exe, partial, L"block") == 82, "Partial replay checkpoint missed");
        const auto partial_hash = media::fingerprint(pp.staging).sha256;
        must_fail([&] { media::recover_transfer(pp.journal, media::TransferGoal::apply); });
        require(media::fingerprint(pp.staging).sha256 == partial_hash &&
                media::fingerprint(pp.source).sha256 == pp.fingerprint.sha256,
                "Ambiguous staging was modified");
        // Relocation recovery is explicit and idempotent in either direction.
        const auto receipts=media::create_private_workspace(sandbox.path/"receipts");
        const auto journal_digest=media::fingerprint(m.journal).sha256;
        media::RecoveryRequest request{receipts,std::string(32,'a'),journal_digest,media::RecoveryAction::transfer_undo};
        require(media::inspect_recovery_receipt(receipts,request.request_id)==media::RecoveryReceiptState::missing,
                "New request unexpectedly exists");
        must_fail([&]{media::recover_transfer(m.journal,media::TransferGoal::apply,{},nullptr,&request);});
        require(media::inspect_recovery_receipt(receipts,request.request_id)==media::RecoveryReceiptState::missing&&
                fs::exists(m.destination),"Wrong-action request was consumed or mutated files");
        media::recover_approved_transfer(m.journal,media::TransferGoal::undo,request);
        require(media::inspect_recovery_receipt(receipts,request.request_id)==media::RecoveryReceiptState::completed,
                "Recovery completion receipt missing");
        must_fail([&]{media::recover_transfer(m.journal,media::TransferGoal::apply,{},nullptr,&request);});
        must_fail([&]{media::recover_transfer(m.journal,media::TransferGoal::undo,{},nullptr,&request);});
        require(fs::exists(m.source)&&!fs::exists(m.destination),"Repeated approval mutated media");
        media::RecoveryRequest stale{receipts,std::string(32,'b'),std::string(64,'0'),media::RecoveryAction::transfer_apply};
        must_fail([&]{media::recover_transfer(m.journal,media::TransferGoal::apply,{},nullptr,&stale);});
        require(media::inspect_recovery_receipt(receipts,stale.request_id)==media::RecoveryReceiptState::missing,
                "Stale request was recorded");
        media::recover_transfer(m.journal, media::TransferGoal::undo);
        require(media::inspect_transfer(m.journal) == media::TransferState::original &&
                media::fingerprint(m.source).identity.same_object(m.fingerprint.identity),
                "Relocation undo failed");
        media::RecoveryRequest interrupted{receipts,std::string(32,'c'),journal_digest,media::RecoveryAction::transfer_apply};
        must_fail([&]{media::recover_transfer(m.journal,media::TransferGoal::apply,{},
            [](media::TransferCheckpoint checkpoint,std::uint64_t){
                if(checkpoint==media::TransferCheckpoint::published)throw std::runtime_error("Injected receipt interruption");
            },&interrupted);});
        require(media::inspect_recovery_receipt(receipts,interrupted.request_id)==media::RecoveryReceiptState::claimed&&
                media::inspect_transfer(m.journal)==media::TransferState::relocated,"Ambiguous completion not retained");
        const auto unresolved=media::inspect_recovery_inventory(receipts,{});
        require(unresolved.requires_review()&&std::ranges::any_of(unresolved.unresolved_claims,
            [&](const media::OperationEvidence& item){return item.request_id==interrupted.request_id;}),
            "Interrupted receipt not included in recovery inventory");
        must_fail([&]{media::recover_transfer(m.journal,media::TransferGoal::apply,{},nullptr,&interrupted);});
        media::recover_transfer(m.journal, media::TransferGoal::apply);
        require(media::inspect_transfer(m.journal) == media::TransferState::relocated,
                "Relocation replay failed");
        write(m.source, "external replacement");
        const auto conflict_hash = media::fingerprint(m.source).sha256;
        must_fail([&] { media::recover_transfer(m.journal, media::TransferGoal::undo); });
        require(media::fingerprint(m.source).sha256 == conflict_hash &&
                media::fingerprint(m.destination).sha256 == m.fingerprint.sha256,
                "Undo overwrote conflicting file");
        const auto quarantine = sandbox.path / "quarantine";
        setup(quarantine, "quarantine bytes");
        const auto qp = media::plan_quarantine(quarantine / "library" / "source.jpg",
            quarantine / "archive", "isolated.jpg", quarantine / "archive" / "q.media-transfer");
        media::execute_transfer(qp);
        require(!fs::exists(qp.source) && fs::exists(qp.destination), "Quarantine failed");
        media::recover_transfer(qp.journal, media::TransferGoal::undo);
        require(media::fingerprint(qp.source).sha256 == qp.fingerprint.sha256 &&
                !fs::exists(qp.destination), "Quarantine restore failed");
        conflicts(sandbox.path / "conflict");
        const auto fault = sandbox.path / "fault";
        setup(fault, std::string(600000, 'a'));
        const auto bad = plan(fault, media::TransferKind::copy);
        must_fail([&] { media::execute_transfer(bad, {}, io_failure); });
        require(!fs::exists(bad.destination) &&
                media::fingerprint(bad.source).sha256 == bad.fingerprint.sha256,
                "Injected failure lost original");
        const auto streams = sandbox.path / "streams";
        setup(streams, "main stream");
        write(fs::path((streams / "library" / "source.jpg").native() + L":extra"), "named stream");
        must_fail([&] { static_cast<void>(plan(streams, media::TransferKind::copy)); });
        std::ofstream corrupt(p.journal, std::ios::binary | std::ios::app);
        corrupt << "corrupt";
        corrupt.close();
        require(media::inspect_transfer(p.journal) == media::TransferState::invalid_journal,
                "Corrupt transfer journal accepted");
        std::cout << "Verified copy and relocation tests passed.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
#else
int main() {
    try {
        must_fail([] { static_cast<void>(media::plan_transfer(media::TransferKind::copy, {}, {}, {})); });
        must_fail([] { media::execute_transfer({}); });
        must_fail([] { media::recover_transfer({}, media::TransferGoal::undo); });
        require(media::inspect_transfer({}) == media::TransferState::invalid_journal,
                "Unsupported platform accepted inspection");
        std::cout << "Transfers fail closed on unsupported platforms.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
#endif
