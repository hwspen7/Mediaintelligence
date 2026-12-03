// Isolated Linux process: replace SQLite's C allocator before initialization.
#include "similarity_search/fingerprint_cache.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <set>
namespace fs=std::filesystem;
namespace {
sqlite3_mem_methods original{};
thread_local std::size_t count{},fail_at{};
thread_local bool armed{},injected{};
bool fail() noexcept{
    if(!armed)return false;
    ++count;
    if(fail_at&&count==fail_at){injected=true;return true;}
    return false;
}
void* allocate(int n){return fail()?nullptr:original.xMalloc(n);}
void* reallocate(void* p,int n){return fail()?nullptr:original.xRealloc(p,n);}
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
struct Scope{
    explicit Scope(std::size_t at){count=0;fail_at=at;injected=false;armed=true;}
    ~Scope(){armed=false;}
};
struct Fixture{
    fs::path root;
    Fixture(){
        root=fs::temp_directory_path()/("media-sqlite-alloc-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(root),"Create isolated fixture");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(root,ec);}
};
void write(const fs::path& path,const std::string& text){
    std::ofstream out(path,std::ios::binary);out<<text;out.close();require(static_cast<bool>(out),"Write fixture");
}
std::set<fs::path> paths(const media::MediaSnapshot& snapshot){
    std::set<fs::path> result;
    for(const auto& row:snapshot.files)require(result.insert(row.file.path).second,"Repeated inventory row");
    return result;
}
}
int main(){
    try{
        require(sqlite3_shutdown()==SQLITE_OK,"SQLite shutdown before allocator install");
        require(sqlite3_config(SQLITE_CONFIG_GETMALLOC,&original)==SQLITE_OK,"Read SQLite allocator");
        auto methods=original;methods.xMalloc=allocate;methods.xRealloc=reallocate;
        require(sqlite3_config(SQLITE_CONFIG_MALLOC,&methods)==SQLITE_OK,"Install SQLite allocator");
        require(sqlite3_initialize()==SQLITE_OK,"Initialize SQLite allocator fixture");
        std::size_t hits{},rejected{},published{};
        {
            Fixture fixture;
            const auto library=fixture.root/"library";fs::create_directory(library);
            for(unsigned i=0;i<32;++i)write(library/(std::to_string(i)+".jpg"),"old");
            media::FingerprintCache cache(fixture.root/"cache.sqlite");
            require(cache.refresh_inventory(library).published,"Initial generation");
            auto baseline=cache.inventory_snapshot(library);
            std::size_t positions{};
            {
                Scope scope(0);
                require(cache.refresh_inventory(library).published,"Measure SQLite allocation positions");
                positions=count;
            }
            require(positions>0&&positions<100000,"Unexpected allocation position count");
            baseline=cache.inventory_snapshot(library);
            // Exercise the first 64 allocations and a stratified sample of
            // later positions, keeping ordinary CI time bounded.
            std::set<std::size_t> selected;
            for(std::size_t i=1;i<=std::min<std::size_t>(64,positions);++i)selected.insert(i);
            for(std::size_t i=1;i<=64;++i)selected.insert(1+(positions-1)*i/64);
            for(const auto position:selected){
                const auto extra=library/"new.jpg";write(extra,"new");
                bool success=false;
                {
                    Scope scope(position);
                    try{success=cache.refresh_inventory(library).published;}
                    catch(const std::exception&){success=false;}
                }
                const bool hit=injected;
                if(hit)++hits;
                const auto after=cache.inventory_snapshot(library);
                if(success){
                    auto expected=paths(baseline);expected.insert(extra);
                    require(after.generation==baseline.generation+1&&paths(after)==expected,
                        "Allocation failure produced partial publication");
                    ++published;
                }else{
                    require(hit,"Unrelated refresh failure");
                    require(after.generation==baseline.generation&&paths(after)==paths(baseline),
                        "Allocation failure changed committed generation");
                    ++rejected;
                }
                require(fs::remove(extra),"Remove owned extra fixture");
                require(cache.refresh_inventory(library).published,"Allocation recovery failed");
                baseline=cache.inventory_snapshot(library);
                require(baseline.files.size()==32,"Allocation recovery inventory mismatch");
                cache.verify_database();
            }
            require(hits>=std::min<std::size_t>(32,positions)&&rejected>0,"Insufficient C allocator fault coverage");
        }
        require(sqlite3_shutdown()==SQLITE_OK,"Shutdown SQLite test allocator");
        require(sqlite3_config(SQLITE_CONFIG_MALLOC,&original)==SQLITE_OK,"Restore SQLite allocator");
        std::cout<<"SQLite C allocator faults: "<<hits<<"; rejected: "<<rejected<<"; complete publications: "<<published<<'\n';
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
