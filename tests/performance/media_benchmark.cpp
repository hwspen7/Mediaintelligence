#include "similarity_search/duplicates.hpp"
#include "similarity_search/fingerprint_cache.hpp"
#include "system_security/private_workspace.hpp"
#include "execution_runtime/platform_resources.hpp"
#include <charconv>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#include <sys/statvfs.h>
#endif
namespace fs=std::filesystem;
namespace {
struct Fixture{
    fs::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        for(int i=0;i<100;++i){
            auto p=fs::temp_directory_path()/("media-bench-"+std::to_string(seed)+"-"+std::to_string(i));
            if(fs::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("Benchmark fixture unavailable");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
double seconds(std::chrono::steady_clock::time_point t){
    return std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();
}
std::uint64_t peak_rss_bytes(){
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS info{};
    if(!GetProcessMemoryInfo(GetCurrentProcess(),&info,sizeof(info)))
        throw std::runtime_error("Read process memory counters failed");
    return static_cast<std::uint64_t>(info.PeakWorkingSetSize);
#else
    rusage usage{};
    if(getrusage(RUSAGE_SELF,&usage)!=0||usage.ru_maxrss<0)
        throw std::runtime_error("Read process RSS failed");
    return static_cast<std::uint64_t>(usage.ru_maxrss)*1024;
#endif
}
// Valid uncompressed BMPs, deterministic pair identities and full-size
// pixel payloads. Generated data, not a natural-image accuracy corpus.
void write_large_bmp(const fs::path& path,unsigned pair,std::vector<char>& pixels){
    std::array<char,54> header{};
    auto put=[&](std::size_t at,std::uint32_t value,unsigned n){
        for(unsigned i=0;i<n;++i)header[at+i]=static_cast<char>((value>>(8*i))&255u);
    };
    header[0]='B';header[1]='M';
    put(2,static_cast<std::uint32_t>(54+pixels.size()),4);put(10,54,4);put(14,40,4);
    put(18,1024,4);put(22,1024,4);put(26,1,2);put(28,24,2);
    put(34,static_cast<std::uint32_t>(pixels.size()),4);
    for(unsigned i=0;i<4;++i)pixels[i]=static_cast<char>((pair>>(8*i))&255u);
    std::ofstream out(path,std::ios::binary);
    out.write(header.data(),static_cast<std::streamsize>(header.size()));
    out.write(pixels.data(),static_cast<std::streamsize>(pixels.size()));
    out.close();if(!out)throw std::runtime_error("Large BMP fixture write failed");
}
void verify_groups(const media::DuplicateReport& report,unsigned count){
    if(!report.complete()||report.groups.size()!=count/2)throw std::runtime_error("Benchmark group count mismatch");
    std::vector<bool> seen(count);
    for(const auto& group:report.groups){
        if(group.files.size()!=2)throw std::runtime_error("Benchmark group size mismatch");
        unsigned indices[2]{};
        for(std::size_t i=0;i<2;++i){
            const auto text=group.files[i].path.stem().string();
            const auto parsed=std::from_chars(text.data(),text.data()+text.size(),indices[i]);
            if(parsed.ec!=std::errc{}||parsed.ptr!=text.data()+text.size()||
               indices[i]>=count||seen[indices[i]])throw std::runtime_error("Benchmark member mismatch");
            seen[indices[i]]=true;
        }
        if(indices[0]/2!=indices[1]/2)throw std::runtime_error("Benchmark false duplicate match");
    }
}
}
int main(int argc,char** argv){
    try{
        unsigned count=512;
        const bool large_media=argc==4&&std::string_view(argv[1])=="--external-media";
        const bool external=large_media||(argc==3&&std::string_view(argv[1])=="--external");
        unsigned workers=8;
        if(large_media){
            const std::string_view arg(argv[3]);
            const auto p=std::from_chars(arg.data(),arg.data()+arg.size(),workers);
            if(p.ec!=std::errc{}||p.ptr!=arg.data()+arg.size()||!workers||workers>8)
                throw std::invalid_argument("Media benchmark workers must be between 1 and 8");
        }
        if(argc==2||external){
            const std::string_view arg(argv[external?2:1]);
            const auto p=std::from_chars(arg.data(),arg.data()+arg.size(),count);
            if(p.ec!=std::errc{}||p.ptr!=arg.data()+arg.size()||count<2||count>(external?10000000u:1000000u)||count%2)
                throw std::invalid_argument("Benchmark count must be even; in-memory cap 1M, external cap 10M");
        }else if(argc!=1)throw std::invalid_argument("Usage: media_benchmark [--external] [file-count]");
        if(large_media&&count>512)throw std::invalid_argument("Large BMP workload capped at 512 files");
        if(count>1000000){
            const auto scratch=fs::temp_directory_path();
            // Scale run must be explicitly provisioned. No ordinary CI run
            // automatically allocates a ten-million-file fixture.
            media::require_storage_capacity(media::discover_storage(scratch),64ull*1024*1024*1024);
#ifndef _WIN32
            struct statvfs info{};
            if(statvfs(scratch.c_str(),&info)!=0||
               (info.f_files&&info.f_favail<static_cast<unsigned long>(count+100000)))
                throw std::runtime_error("Large workload inode capacity unavailable");
#endif
        }
        Fixture fixture;
        const auto library=fixture.path/"library";
        fs::create_directory(library);
        std::vector<char> pixels;
        if(large_media){
            pixels.resize(1024u*1024u*3u);
            for(std::size_t i=0;i<pixels.size();++i)pixels[i]=static_cast<char>((i*37u+i/1024u)&255u);
        }
        for(unsigned i=0;i<count;++i){
            const auto directory=library/std::to_string(i/256);
            fs::create_directory(directory);
            if(large_media){write_large_bmp(directory/(std::to_string(i)+".bmp"),i/2,pixels);continue;}
            std::ofstream out(directory/(std::to_string(i)+".jpg"),std::ios::binary);
            out<<std::to_string(i/2)<<std::string(1024,'x');
            out.close();
            if(!out)throw std::runtime_error("Benchmark fixture write failed");
        }
        auto start=std::chrono::steady_clock::now();
        if(external){
            const auto private_dir=media::create_private_workspace(fixture.path/"private");
            media::FingerprintCache cache(private_dir/"external.sqlite");
            // The generated million-file fixture can exceed the normal
            // 262144-page policy, particularly with long absolute Windows paths.
            // Provision an explicit bounded test budget, never change the
            // production default or the exact-membership and memory oracles.
            if(count>=1000000){
                auto settings=cache.load_settings();
                settings.value.database_pages=count>1000000?8388608:1048576;
                const auto usage=cache.database_usage();
                media::require_storage_capacity(media::discover_storage(private_dir),
                    settings.value.database_pages*usage.page_bytes,64ull*1024*1024);
                static_cast<void>(cache.save_settings(settings.value,settings.generation));
            }
            const auto page_budget=cache.load_settings().value.database_pages;
            const auto page_bytes=cache.database_usage().page_bytes;
            if(large_media){
                auto settings=cache.load_settings();
                settings.value.workers=workers;
                settings.value.io_global=workers;
                settings.value.io_per_volume=workers;
                static_cast<void>(cache.save_settings(settings.value,settings.generation));
                std::vector<char>().swap(pixels);
            }
            start=std::chrono::steady_clock::now();
            std::uint64_t staged{},verified_groups{},members_before_commit{};
            auto phase="candidate_staging";
            const auto result=cache.refresh_external_duplicates(library,{},[&](auto checkpoint,std::uint64_t n){
                switch(checkpoint){
                case media::ExternalCheckpoint::candidate_staged: staged=n;break;
                case media::ExternalCheckpoint::member_verified: phase="member_verification";verified_groups=n;break;
                case media::ExternalCheckpoint::before_commit: phase="namespace_recheck_and_commit";members_before_commit=n;break;
                }
            });
            const auto compute_seconds=seconds(start);
            if(!result.published||result.files!=count||result.groups!=count/2||result.members!=count){
                std::cerr<<"External benchmark counts mismatch: expected_files="<<count
                         <<" expected_groups="<<count/2<<" expected_members="<<count
                         <<" published="<<result.published<<" cancelled="<<result.cancelled
                         <<" files="<<result.files<<" groups="<<result.groups<<" members="<<result.members
                         <<" aliases="<<result.aliases<<" phase="<<phase<<" staged="<<staged
                         <<" verified_groups="<<verified_groups<<" members_before_commit="<<members_before_commit
                         <<" database_page_budget="<<page_budget<<" page_bytes="<<page_bytes
                         <<" compute_seconds="<<compute_seconds<<'\n';
                for(const auto& issue:result.issues)std::cerr<<"External index issue: "<<issue.message<<'\n';
                throw std::runtime_error("External benchmark counts mismatch");
            }
            start=std::chrono::steady_clock::now();
            // Independent membership oracle, not the algorithm's group count.
            std::vector<bool> seen(count);
            media::ExternalCursor cursor{result.generation,{},{}};
            std::string digest;
            unsigned previous{},members{},groups{},total{};
            const auto finish=[&]{
                if(!members)return;
                if(members!=2)throw std::runtime_error("External group size mismatch");
                ++groups;
            };
            for(;;){
                const auto page=cache.external_duplicates_page(cursor,256);
                for(const auto& row:page.members){
                    unsigned index{};
                    const auto text=row.path.stem().string();
                    const auto parsed=std::from_chars(text.data(),text.data()+text.size(),index);
                    if(parsed.ec!=std::errc{}||parsed.ptr!=text.data()+text.size()||index>=count||seen[index])
                        throw std::runtime_error("External benchmark member mismatch");
                    seen[index]=true;++total;
                    if(digest!=row.digest){finish();digest=row.digest;members=1;previous=index;}
                    else{
                        if(index/2!=previous/2)throw std::runtime_error("External false duplicate");
                        ++members;
                    }
                }
                if(!page.has_more)break;
                cursor=page.next;
            }
            finish();
            if(total!=count||groups!=count/2)throw std::runtime_error("External membership oracle incomplete");
            const auto page_seconds=seconds(start);
            std::cout<<"{\"files\":"<<count<<",\"groups\":"<<groups<<",\"members\":"<<total
                     <<",\"compute_seconds\":"<<compute_seconds<<",\"page_seconds\":"<<page_seconds
                     <<",\"hash_workers\":"<<result.hash_workers
                     <<",\"input_bytes\":"<<(large_media?static_cast<std::uint64_t>(count)*(54u+1024u*1024u*3u):0u)
                     <<",\"queue_input_peak\":"<<result.queued_input_bytes<<",\"queue_result_peak\":"<<result.queued_result_bytes
                     <<",\"database_page_budget\":"<<page_budget
                     <<",\"database_page_bytes\":"<<page_bytes
                     <<",\"database_allocated_pages\":"<<cache.database_usage().allocated_pages
                     <<",\"peak_rss_bytes\":"<<peak_rss_bytes()<<"}\n";
            return 0;
        }
        const auto inventory=media::scan(library);
        const auto scan_seconds=seconds(start);
        if(!inventory.complete()||inventory.files.size()!=count)throw std::runtime_error("Benchmark scan mismatch");
        media::FingerprintCache cache(fixture.path/"benchmark.sqlite");
        start=std::chrono::steady_clock::now();
        const auto index=cache.refresh_inventory(library);
        const auto index_seconds=seconds(start);
        if(!index.published||index.added!=count)throw std::runtime_error("Benchmark index mismatch");
        start=std::chrono::steady_clock::now();
        const auto cold=media::find_exact_duplicates(inventory,8,{},&cache);
        const auto cold_seconds=seconds(start);
        start=std::chrono::steady_clock::now();
        const auto warm=media::find_exact_duplicates(inventory,8,{},&cache);
        const auto warm_seconds=seconds(start);
        verify_groups(cold,count);verify_groups(warm,count);
        if(warm.cache_hits!=count)throw std::runtime_error("Benchmark cache hit mismatch");
        std::cout<<"{\"files\":"<<count<<",\"groups\":"<<warm.groups.size()
                 <<",\"scan_seconds\":"<<scan_seconds<<",\"index_seconds\":"<<index_seconds
                 <<",\"cold_seconds\":"<<cold_seconds<<",\"warm_seconds\":"<<warm_seconds
                 <<",\"verified_cache_hits\":"<<warm.verified_cache_hits<<",\"cache_hits\":"<<warm.cache_hits<<",\"peak_rss_bytes\":"<<peak_rss_bytes()<<"}\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
