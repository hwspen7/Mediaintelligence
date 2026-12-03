#include "similarity_search/workspace_index.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid operation accepted");}
struct Fixture{
    fs::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        for(int i=0;i<100;++i){
            auto p=fs::temp_directory_path()/("media-workspace-index-"+std::to_string(seed)+"-"+std::to_string(i));
            if(fs::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("Fixture unavailable");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
void write(const fs::path& path,const std::string& data){std::ofstream out(path,std::ios::binary);out<<data;out.close();require(static_cast<bool>(out),"Write fixture");}
}
int main(){
    try{
        Fixture f;
        const auto library=f.path/"library";
        fs::create_directory(library);
        write(library/"secret-name.jpg","original");
        const auto workspace=media::create_workspace_layout(f.path/"workspace");
        rejects([&]{static_cast<void>(media::refresh_workspace_index(workspace.root,f.path));});
        rejects([&]{static_cast<void>(media::refresh_workspace_index(workspace.root,workspace.cache));});
        const auto config=media::save_workspace_settings(workspace.root,{1,1,1,1024},0);
        require(config.generation==1&&media::load_workspace_settings(workspace.root).value.workers==1,"Workspace settings persistence");
        rejects([&]{static_cast<void>(media::save_workspace_settings(workspace.root,{},0));});
        rejects([&]{static_cast<void>(media::workspace_external_duplicates(workspace.root,workspace.models));});
        rejects([&]{static_cast<void>(media::workspace_exact_duplicates(workspace.root,f.path));});
        const auto external=media::workspace_external_duplicates(workspace.root,library);
        require(external.published&&external.hash_workers==1&&external.files==1,"Workspace external config ignored");
        const auto exact=media::workspace_exact_duplicates(workspace.root,library);
        require(exact.complete()&&exact.groups.empty(),"Workspace exact scan failed");
        const auto first=media::refresh_workspace_index(workspace.root,library);
        require(first.refresh.published&&first.completion_recorded&&first.refresh.added==1,"Workspace refresh failed");
        const auto db=first.database;
        const auto corrupt=std::string("corrupt database");
        write(db,corrupt);
        const auto original=media::fingerprint(db);
        const auto failure=media::refresh_workspace_index(workspace.root,library);
        require(!failure.refresh.published&&failure.completion_recorded,"Corrupt database accepted");
        const auto rebuilt=media::rebuild_workspace_index(workspace.root,library,std::string(32,'a'));
        require(rebuilt.refresh.published&&rebuilt.completion_recorded&&rebuilt.database!=db,
                "Separate rebuild failed");
        require(media::fingerprint(db).sha256==original.sha256,"Rebuild modified original database");
        const auto repeated=media::rebuild_workspace_index(workspace.root,library,std::string(32,'a'));
        require(!repeated.refresh.published&&repeated.completion_recorded,"Rebuild reused existing directory");
        media::FingerprintCache diagnostics(workspace.diagnostics/"events.sqlite");
        const auto recent=diagnostics.recent_diagnostics();
        require(recent.size()==8&&recent.front().event.outcome==media::DiagnosticOutcome::failed,
                "Diagnostic outcome history mismatch");
        for(int i=0;i<12;++i)
            diagnostics.record_diagnostic({media::DiagnosticOperation::inventory,media::DiagnosticOutcome::succeeded,1,2,0},5);
        const auto bounded=diagnostics.recent_diagnostics();
        require(bounded.size()==5&&bounded.front().sequence==20&&bounded.back().sequence==16,
                "Diagnostic retention mismatch");
        require(media::fingerprint(library/"secret-name.jpg").identity.size==8,"Media modified");
        std::cout<<"Trusted workspace index, isolated rebuild and bounded diagnostics passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
