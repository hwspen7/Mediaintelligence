// Windows-only integration fixture. Requires an explicitly provisioned,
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
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string_view>
namespace fs=std::filesystem;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
struct Fixture {
    fs::path path;
    explicit Fixture(const fs::path& mount){
        wchar_t volume[MAX_PATH+1]{},filesystem[32]{},label[MAX_PATH+1]{};
        if(!GetVolumePathNameW(mount.c_str(),volume,MAX_PATH+1)||!fs::equivalent(mount,fs::path(volume)))
            throw std::runtime_error("Supply the dedicated volume root");
        if(GetDriveTypeW(volume)!=DRIVE_FIXED||
           !GetVolumeInformationW(volume,label,MAX_PATH+1,nullptr,nullptr,nullptr,filesystem,32)||
           std::wstring_view(label)!=L"MEDIA_TEST_CAP"||std::wstring_view(filesystem)!=L"NTFS")
            throw std::runtime_error("Require a dedicated MEDIA_TEST_CAP NTFS test volume");
        wchar_t system[MAX_PATH+1]{},system_volume[MAX_PATH+1]{};
        const auto size=GetWindowsDirectoryW(system,MAX_PATH+1);
        if(!size||size>MAX_PATH||!GetVolumePathNameW(system,system_volume,MAX_PATH+1)||
           fs::equivalent(mount,fs::path(system_volume)))
            throw std::runtime_error("Refuse Windows system volume");
        const auto resources=media::discover_storage(mount);
        require(resources.capacity>=96ull*1024*1024&&resources.capacity<=256ull*1024*1024,
            "Unexpected test volume capacity");
        require(resources.available>=80ull*1024*1024,"Test volume lacks initial capacity");
        for(const auto& item:fs::directory_iterator(mount)){
            const auto name=item.path().filename().wstring();
            if(name!=L"System Volume Information"&&name!=L"$RECYCLE.BIN")
                throw std::runtime_error("Test volume is not empty");
        }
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
    const HANDLE fd=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr);
    if(fd==INVALID_HANDLE_VALUE)
        throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),"Create capacity filler");
    struct Guard{HANDLE fd;~Guard(){CloseHandle(fd);}} guard{fd};
    std::array<char,65536> bytes{};
    bool exhausted=false;
    for(unsigned n=0;n<8192;++n){
        DWORD written{};
        if(!WriteFile(fd,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)){
            const auto error=GetLastError();
            require(error==ERROR_DISK_FULL||error==ERROR_HANDLE_DISK_FULL,"Expected kernel disk-full error");
            require(media::classify_storage_error(std::error_code(static_cast<int>(error),std::system_category()))==
                media::FaultKind::capacity,"Disk-full classification failed");
            exhausted=true;break;
        }
        require(written>0,"Unexpected zero-byte filler write");
    }
    require(exhausted,"Did not observe kernel disk-full within safety bound");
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
int wmain(int argc,wchar_t** argv){
    try{
        require(argc==2,"Expected dedicated bounded NTFS test volume root");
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
        std::cout<<"Kernel Windows disk-full observed; previous generation preserved; 514 members verified after recovery.\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
