#include "similarity_search/workspace_index.hpp"
#include "system_security/path_policy.hpp"
#include <algorithm>
#include "execution_runtime/io_scheduler.hpp"
#include "execution_runtime/platform_resources.hpp"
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
void require_disjoint(const WorkspaceLayout& layout,const fs::path& library){
    require_real_directory_chain(library);
    if(contains(library,layout.root)||contains(layout.root,library))
        throw std::runtime_error("Workspace and library must not overlap");
}
WorkspaceIndexResult run(const fs::path& workspace,const fs::path& input,
    const std::string* rebuild,std::stop_token stop){
    const auto layout=open_workspace_layout(workspace);
    const auto library=checked_absolute_path(input);
    require_disjoint(layout,library);
    const auto settings=load_workspace_settings(workspace).value;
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
        static_cast<void>(cache.set_database_page_limit(settings.database_pages));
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
SettingsSnapshot load_workspace_settings(const fs::path& workspace){
    const auto layout=open_workspace_layout(workspace);
    FingerprintCache config(layout.cache/"configuration.sqlite",DatabaseOpenPolicy::trusted_shared);
    return config.load_settings();
}
SettingsSnapshot save_workspace_settings(const fs::path& workspace,const RuntimeSettings& value,std::uint64_t expected){
    const auto layout=open_workspace_layout(workspace);
    FingerprintCache config(layout.cache/"configuration.sqlite",DatabaseOpenPolicy::trusted_shared);
    return config.save_settings(value,expected);
}
DuplicateReport workspace_exact_duplicates(const fs::path& workspace,const fs::path& input,std::stop_token stop){
    const auto layout=open_workspace_layout(workspace);
    const auto library=checked_absolute_path(input);
    require_disjoint(layout,library);
    const auto settings=load_workspace_settings(workspace).value;
    FingerprintCache cache(layout.cache/"media.sqlite",DatabaseOpenPolicy::trusted_shared);
    static_cast<void>(cache.set_database_page_limit(settings.database_pages));
    IoScheduler io(settings.io_global,settings.io_per_volume);
    const auto storage=observe_storage_identity(library);
    if(storage.topology.complete){
        std::vector<std::uint32_t> disks;
        for(const auto& disk:storage.topology.disks)disks.push_back(disk.disk_number);
        io.register_volume_disks(storage.volume,disks);
    }
    auto result=find_exact_duplicates(scan(library,stop),settings.workers,stop,&cache,nullptr,&io);
    if(result.complete()){
        try{verify_storage_identity(library,storage);}
        catch(const std::exception& e){result.groups.clear();result.issues.push_back({library,e.what()});}
    }
    return result;
}
ExternalDuplicateSummary workspace_external_duplicates(const fs::path& workspace,const fs::path& input,std::stop_token stop){
    const auto layout=open_workspace_layout(workspace);
    const auto library=checked_absolute_path(input);
    require_disjoint(layout,library);
    const auto settings=load_workspace_settings(workspace).value;
    FingerprintCache cache(layout.cache/"external.sqlite",DatabaseOpenPolicy::trusted_shared);
    return cache.refresh_external_duplicates(library,stop,{},settings);
}

}
