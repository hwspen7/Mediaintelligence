#include "similarity_search/fingerprint_cache.hpp"
#include "system_security/private_workspace.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <atomic>
#include <thread>
#include <array>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
struct Fixture{
    fs::path path;
    Fixture(){
        const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
        path=fs::temp_directory_path()/("media-concurrent-db-"+std::to_string(stamp));
        require(fs::create_directory(path),"Create test fixture");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
void write(const fs::path& path,const std::string& content){
    std::ofstream out(path,std::ios::binary);out<<content;out.close();
    require(static_cast<bool>(out),"Fixture write failed");
}
constexpr unsigned writes_per_child=32;
int compete(const fs::path& db){
    media::FingerprintCache cache(db,media::DatabaseOpenPolicy::trusted_shared);
    unsigned committed{};
    for(unsigned attempts=0;committed<writes_per_child&&attempts<2048;++attempts){
        auto snapshot=cache.load_settings();
        snapshot.value.workers=(snapshot.value.workers%8)+1;
        try{static_cast<void>(cache.save_settings(snapshot.value,snapshot.generation));++committed;}
        catch(const std::runtime_error&){std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    }
    require(committed==writes_per_child,"Child writer exhausted retries");
    return 0;
}
#ifdef _WIN32
class Child {
    HANDLE process_{};
public:
    Child(const fs::path& exe,const fs::path& db){
        std::wstring command=L"\""+exe.native()+L"\" child \""+db.native()+L"\"";
        STARTUPINFOW info{};info.cb=sizeof(info);
        PROCESS_INFORMATION process{};
        if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&info,&process))
            throw std::runtime_error("Create database writer child failed");
        process_=process.hProcess;CloseHandle(process.hThread);
    }
    ~Child(){if(process_){TerminateProcess(process_,99);WaitForSingleObject(process_,5000);CloseHandle(process_);}}
    Child(const Child&)=delete;
    Child& operator=(const Child&)=delete;
    void finish(){
        if(WaitForSingleObject(process_,30000)!=WAIT_OBJECT_0)throw std::runtime_error("Writer child timeout");
        DWORD code{};
        require(GetExitCodeProcess(process_,&code)&&code==0,"Writer child failed");
        CloseHandle(process_);process_=nullptr;
    }
};
#else
class Child {
    pid_t pid_{};
public:
    Child(const fs::path& exe,const fs::path& db){
        const auto program=exe.string(),database=db.string();
        pid_=fork();
        if(pid_<0)throw std::runtime_error("Fork database writer failed");
        if(pid_==0){
            execl(program.c_str(),program.c_str(),"child",database.c_str(),static_cast<char*>(nullptr));
            _exit(127);
        }
    }
    ~Child(){if(pid_>0){kill(pid_,SIGKILL);while(waitpid(pid_,nullptr,0)<0&&errno==EINTR){}}}
    Child(const Child&)=delete;
    Child& operator=(const Child&)=delete;
    void finish(){
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        for(;;){
            int status{};
            const auto result=waitpid(pid_,&status,WNOHANG);
            if(result==pid_){pid_=0;require(WIFEXITED(status)&&WEXITSTATUS(status)==0,"Writer child failed");return;}
            if(result<0&&errno!=EINTR)throw std::runtime_error("Wait for writer child failed");
            if(std::chrono::steady_clock::now()>=deadline)throw std::runtime_error("Writer child timeout");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
};
#endif
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv){
#else
int main(int argc,char** argv){
#endif
    try{
        if(argc==3)return compete(fs::path(argv[2]));
        require(argc==1,"Unexpected test arguments");
        const auto exe=fs::absolute(fs::path(argv[0]));
        Fixture fixture;
        const auto library=fixture.path/"library";
        fs::create_directory(library);write(library/"a.jpg","one");
        const auto work=media::create_private_workspace(fixture.path/"private");
        const auto db=work/"shared.sqlite";
        using media::DatabaseOpenPolicy;
        media::FingerprintCache writer(db,DatabaseOpenPolicy::trusted_shared);
        const auto initial=writer.refresh_inventory(library);
        require(initial.published&&initial.generation==1,"Initial snapshot failed");
        media::FingerprintCache reader(db,DatabaseOpenPolicy::trusted_shared);
        write(library/"b.jpg","two");
        bool observed=false;
        const auto updated=writer.refresh_inventory(library,{},[&](const media::MediaFile&){
            if(observed)return;
            const auto old=reader.inventory_snapshot(library);
            require(old.generation==1&&old.files.size()==1,"Uncommitted inventory leaked");
            observed=true;
        });
        require(observed&&updated.published&&updated.generation==2,"Publication failed");
        require(reader.inventory_snapshot(library).files.size()==2,"New snapshot invisible");
        std::atomic_uint wins{};
        auto save=[&](media::FingerprintCache& cache){
            try{static_cast<void>(cache.save_settings({},0));++wins;}
            catch(const std::runtime_error&){}
        };
        std::jthread a([&]{save(writer);}),b([&]{save(reader);});
        a.join();b.join();
        require(wins==1&&writer.load_settings().generation==1&&reader.load_settings().generation==1,
            "Concurrent configuration CAS failed");
        Child first(exe,db),second(exe,db),third(exe,db),fourth(exe,db);
        first.finish();second.finish();third.finish();fourth.finish();
        require(writer.load_settings().generation==1+4*writes_per_child&&
            reader.load_settings().generation==1+4*writes_per_child,"Multi-process updates lost");
        writer.verify_database();reader.verify_database();
        std::cout<<"Trusted shared database snapshot isolation and competing writers passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
