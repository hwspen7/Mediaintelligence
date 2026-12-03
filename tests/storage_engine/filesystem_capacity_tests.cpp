// Linux-only integration fixture. Requires an explicitly provisioned,
// disposable, bounded filesystem. Never fill a caller's ordinary volume.
#include "similarity_search/fingerprint_cache.hpp"
#include "system_security/private_workspace.hpp"
#include "execution_runtime/platform_resources.hpp"
#include <array>
#include <cerrno>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <fcntl.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <linux/magic.h>
namespace fs=std::filesystem;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
struct Fixture {
    fs::path path;
    explicit Fixture(const fs::path& mount){
        struct statfs info{};
        if(statfs(mount.c_str(),&info)!=0||info.f_type!=TMPFS_MAGIC)
            throw std::runtime_error("Capacity test requires a disposable tmpfs");
        const auto capacity=media::discover_storage(mount).capacity;
        require(capacity>=96ull*1024*1024&&capacity<=160ull*1024*1024,"Unexpected disposable filesystem size");
        path=mount/("media-capacity-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(path),"Create exclusive capacity fixture");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
void write(const fs::path& path,const std::string& bytes){
    std::ofstream stream(path,std::ios::binary);stream<<bytes;stream.close();
    require(static_cast<bool>(stream),"Write fixture");
}
void fill_until_enospc(const fs::path& path){
    const int fd=open(path.c_str(),O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);
    if(fd<0)throw std::system_error(errno,std::generic_category(),"Create capacity filler");
    struct Guard{int fd;~Guard(){close(fd);}} guard{fd};
    std::array<char,65536> bytes{};
    bool exhausted=false;
    for(unsigned i=0;i<4096;++i){
        const auto result=::write(fd,bytes.data(),bytes.size());
        if(result<0){
            if(errno==EINTR){--i;continue;}
            if(errno!=ENOSPC)throw std::system_error(errno,std::generic_category(),"Fill capacity fixture");
            require(media::classify_storage_error(std::error_code(errno,std::generic_category()))==media::FaultKind::capacity,
                    "ENOSPC classification failed");
            exhausted=true;break;
        }
        require(result>0,"Unexpected zero-byte filler write");
    }
    require(exhausted,"Did not observe real kernel ENOSPC within safety bound");
}
std::size_t members(media::FingerprintCache& cache,std::uint64_t generation){
    std::size_t count{};
    media::ExternalCursor cursor{generation,{},{}};
    for(;;){
        const auto page=cache.external_duplicates_page(cursor,64);
        count+=page.members.size();
        if(!page.has_more)return count;
        cursor=page.next;
    }
}
}
int main(int argc,char** argv){
    try{
        require(argc==2,"Expected dedicated bounded tmpfs mount");
        Fixture fixture(fs::canonical(argv[1]));
        const auto library=fixture.path/"library";fs::create_directory(library);
        const auto workspace=media::create_private_workspace(fixture.path/"private");
        write(library/"a.jpg","pair");write(library/"b.jpg","pair");
        media::FingerprintCache cache(workspace/"external.sqlite");
        const auto baseline=cache.refresh_external_duplicates(library);
        require(baseline.published&&baseline.members==2,"Initial generation failed");
        for(int i=0;i<512;++i)write(library/(std::to_string(i)+".jpg"),std::to_string(i/2));
        const auto filler=fixture.path/"capacity-filler";
        bool injected=false;
        const auto failed=cache.refresh_external_duplicates(library,{},[&](auto point,std::uint64_t count){
            if(point==media::ExternalCheckpoint::candidate_staged&&count==1){
                fill_until_enospc(filler);injected=true;
            }
        });
        require(injected&&!failed.published&&!failed.issues.empty(),"Filesystem exhaustion published partial data");
        require(fs::remove(filler),"Remove fixture filler");
        require(members(cache,baseline.generation)==2,"Prior published generation lost");
        const auto resumed=cache.refresh_external_duplicates(library);
        require(resumed.published&&resumed.generation==baseline.generation+1&&resumed.members==514,
                "Failed to resume after restoring capacity");
        cache.verify_database();
        std::cout<<"Kernel ENOSPC observed; previous generation preserved; 514 members verified after recovery.\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
