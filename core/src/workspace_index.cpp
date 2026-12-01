#include "media/workspace_index.hpp"
#include "media/path_policy.hpp"
#include <algorithm>
#include <chrono>
#include <stdexcept>
namespace media {
namespace fs=std::filesystem;
namespace {
bool contains(const fs::path& parent,fs::path child){
    for(;;){
        if(fs::equivalent(parent,child))return true;
        const auto next=child.parent_path();
        if(next==child||next.empty())return false;
        child=next;
    }
}
WorkspaceIndexResult run(const fs::path& workspace,const fs::path& input,
    const std::string* rebuild,std::stop_token stop){
    const auto layout=open_workspace_layout(workspace);
    const auto library=checked_absolute_path(input);
    require_real_directory_chain(library);
    if(contains(library,layout.root)||contains(layout.root,library))
        throw std::runtime_error("Workspace and library must not overlap");
    if(stop.stop_requested())throw Cancelled{};
    if(rebuild && (rebuild->size()!=32||!std::ranges::all_of(*rebuild,[](char c){
        return (c>='0'&&c<='9')||(c>='a'&&c<='f');
    })))throw std::invalid_argument("Invalid rebuild identifier");
    FingerprintCache diagnostics(layout.diagnostics/"events.sqlite",DatabaseOpenPolicy::trusted_shared);
    const auto operation=rebuild?DiagnosticOperation::rebuild:DiagnosticOperation::inventory;
    diagnostics.record_diagnostic({operation,DiagnosticOutcome::started,0,0,0});
    const auto start=std::chrono::steady_clock::now();
    WorkspaceIndexResult result;
    try{
        result.database=layout.cache/"media.sqlite";
        if(rebuild){
            const auto directory=create_private_workspace(layout.cache/("rebuild-"+*rebuild));
            result.database=directory/"media.sqlite";
        }
        FingerprintCache cache(result.database,DatabaseOpenPolicy::trusted_shared);
        result.refresh=cache.refresh_inventory(library,stop);
    }catch(const Cancelled&){result.refresh.cancelled=true;}
    catch(const DatabaseError& e){
        result.refresh.issues.push_back({{},"Workspace database operation failed"});
        const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-start).count();
        try{
            diagnostics.record_diagnostic({operation,DiagnosticOutcome::failed,0,
                static_cast<std::uint64_t>(elapsed),e.code()});
            result.completion_recorded=true;
        }catch(const std::exception&){}
        return result;
    }catch(const std::exception& e){result.refresh.issues.push_back({{},e.what()});}
    const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now()-start).count();
    const auto outcome=result.refresh.published?DiagnosticOutcome::succeeded:
        result.refresh.cancelled?DiagnosticOutcome::cancelled:DiagnosticOutcome::failed;
    try{
        diagnostics.record_diagnostic({operation,outcome,
            result.refresh.added+result.refresh.changed+result.refresh.unchanged,
            static_cast<std::uint64_t>(elapsed),0});
        result.completion_recorded=true;
    }catch(const std::exception&){}
    return result;
}
}
WorkspaceIndexResult refresh_workspace_index(const fs::path& workspace,const fs::path& library,std::stop_token stop){
    return run(workspace,library,nullptr,stop);
}
WorkspaceIndexResult rebuild_workspace_index(const fs::path& workspace,const fs::path& library,
    const std::string& rebuild_id,std::stop_token stop){
    return run(workspace,library,&rebuild_id,stop);
}
}
