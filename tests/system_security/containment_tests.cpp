#include "system_security/private_workspace.hpp"
#include "system_security/worker_containment.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#ifndef _WIN32
#include <sys/stat.h>
#endif
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F> void reject(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,"Invalid operation accepted");}
struct Fixture{
    fs::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        for(int i=0;i<100;++i){
            auto p=fs::temp_directory_path()/("media-worker-"+std::to_string(seed)+"-"+std::to_string(i));
            if(fs::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("Cannot create fixture");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
int run(const fs::path& exe){
    Fixture fixture;
    const auto layout=media::create_workspace_layout(fixture.path/"managed");
    const auto reopened=media::open_workspace_layout(layout.root);
    require(reopened.cache==layout.cache&&reopened.models==layout.models&&
        reopened.receipts==layout.receipts&&reopened.temporary==layout.temporary&&
        reopened.diagnostics==layout.diagnostics,"Workspace layout reopen mismatch");
    reject([&]{static_cast<void>(media::create_workspace_layout(layout.root));});
    fs::remove(layout.models);
    reject([&]{static_cast<void>(media::open_workspace_layout(layout.root));});
    require(!fs::exists(layout.models),"Reopen silently created missing directory");
    static_cast<void>(media::create_private_workspace(layout.models));
    static_cast<void>(media::open_workspace_layout(layout.root));
#ifndef _WIN32
    require(chmod(layout.cache.c_str(),0755)==0,"Permission fixture failed");
    reject([&]{static_cast<void>(media::open_workspace_layout(layout.root));});
    require(chmod(layout.cache.c_str(),0700)==0,"Restore fixture mode failed");
#endif
    const auto workspace=media::create_private_workspace(fixture.path/"private");
    media::verify_private_workspace(workspace);
    require(fs::is_directory(workspace),"Workspace missing");
    reject([&]{static_cast<void>(media::create_private_workspace(workspace));});
    {std::ofstream out(workspace/"sentinel");out<<"preserve";}
    reject([&]{static_cast<void>(media::create_private_workspace(workspace/"sentinel"));});
    const auto fp=media::fingerprint(exe);
    const media::ArtifactExpectation expected{fp.identity.size,fp.sha256};
#ifdef _WIN32
    auto exited=media::run_contained_worker(exe,expected,workspace,"exit");
    require(exited.outcome==media::WorkerOutcome::exited && exited.exit_code==42,"Worker exit mismatch");
    auto timed=media::run_contained_worker(exe,expected,workspace,"sleep",{256*1024*1024,100});
    require(timed.outcome==media::WorkerOutcome::timed_out,"Worker timeout ignored");
    std::stop_source stop;
    stop.request_stop();
    require(media::run_contained_worker(exe,expected,workspace,"sleep",{},stop.get_token()).outcome==
        media::WorkerOutcome::cancelled,"Worker pre-cancellation ignored");
    reject([&]{static_cast<void>(media::run_contained_worker(exe,{fp.identity.size,std::string(64,'0')},workspace,"exit"));});
#else
    reject([&]{static_cast<void>(media::run_contained_worker(exe,expected,workspace,"exit"));});
#endif
    require(fs::file_size(workspace/"sentinel")==8,"Workspace file modified");
    std::cout<<"Private workspace and worker containment tests passed.\n";
    return 0;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv){
    if(argc==2 && std::wstring(argv[1])==L"exit")return 42;
    if(argc==2 && std::wstring(argv[1])==L"sleep"){
        std::this_thread::sleep_for(std::chrono::seconds(10));return 0;
    }
#else
int main(int argc,char** argv){
    static_cast<void>(argc);
#endif
    try{return run(fs::absolute(argv[0]));}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
