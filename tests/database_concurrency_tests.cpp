#include "media/fingerprint_cache.hpp"
#include "media/private_workspace.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <atomic>
#include <thread>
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
}
int main(){
    try{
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
        writer.verify_database();reader.verify_database();
        std::cout<<"Trusted shared database snapshot isolation and competing writers passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
