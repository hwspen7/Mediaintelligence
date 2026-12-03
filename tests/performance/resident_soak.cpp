// Repeated external scans in ONE process and ONE database connection.
// This complements the existing independent-process soak harness.
#include "similarity_search/fingerprint_cache.hpp"
#include "system_security/private_workspace.hpp"
#include "execution_runtime/resource_budget.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <unistd.h>
#endif
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
unsigned number(const char* arg){
    const std::string_view s(arg);unsigned value{};
    const auto p=std::from_chars(s.data(),s.data()+s.size(),value);
    if(p.ec!=std::errc{}||p.ptr!=s.data()+s.size())throw std::invalid_argument("Invalid soak integer");
    return value;
}
std::uint64_t rss(){
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    require(GetProcessMemoryInfo(GetCurrentProcess(),&counters,sizeof(counters))!=FALSE,"Read working set");
    return static_cast<std::uint64_t>(counters.WorkingSetSize);
#else
    std::ifstream in("/proc/self/statm");std::uint64_t total{},resident{};
    const auto page=sysconf(_SC_PAGESIZE);
    require(page>0&&static_cast<bool>(in>>total>>resident),"Read process RSS");
    return resident*static_cast<std::uint64_t>(page);
#endif
}
struct Fixture{
    fs::path path;
    Fixture(){
        path=fs::temp_directory_path()/("media-resident-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(path),"Create resident fixture");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
void verify(media::FingerprintCache& cache,const media::ExternalDuplicateSummary& result,unsigned count){
    require(result.published&&result.files==count&&result.groups==count/2&&result.members==count,
        "Resident scan cardinality");
    require(result.queued_input_bytes<=2*1024*1024&&result.queued_result_bytes<=2*1024*1024,
        "Resident queue bound");
    std::vector<bool> seen(count);
    media::ExternalCursor cursor{result.generation,{},{}};
    std::string digest;unsigned first{},members{},total{},groups{};
    auto finish=[&]{if(members){require(members==2,"Incorrect resident group size");++groups;}};
    for(;;){
        const auto page=cache.external_duplicates_page(cursor,256);
        for(const auto& row:page.members){
            const auto value=number(row.path.stem().string().c_str());
            require(value<count&&!seen[value],"Repeated or invalid resident member");
            seen[value]=true;++total;
            if(row.digest!=digest){finish();digest=row.digest;first=value;members=1;}
            else{require(value/2==first/2,"Incorrect resident pair");++members;}
        }
        if(!page.has_more)break;
        cursor=page.next;
    }
    finish();require(total==count&&groups==count/2,"Resident oracle mismatch");
}
}
int main(int argc,char** argv){
    try{
        require(argc==4,"Usage: media_resident_soak <even-files> <seconds> <workers>");
        const auto count=number(argv[1]),duration=number(argv[2]),workers=number(argv[3]);
        require(count>=2&&count<=100000&&count%2==0&&duration>=1&&duration<=604800&&workers>=1&&workers<=8,
            "Invalid resident soak workload");
        Fixture fixture;
        const auto library=fixture.path/"library";fs::create_directory(library);
        for(unsigned i=0;i<count;++i){
            const auto directory=library/std::to_string(i/256);fs::create_directory(directory);
            std::ofstream out(directory/(std::to_string(i)+".jpg"),std::ios::binary);
            out<<i/2<<std::string(1024,'x');out.close();require(static_cast<bool>(out),"Write resident fixture");
        }
        const auto workspace=media::create_private_workspace(fixture.path/"private");
        media::FingerprintCache cache(workspace/"external.sqlite");
        const media::RuntimeSettings settings{workers,workers,workers,262144};
        const auto initial_handles=media::reader_handle_budget().used(),initial_buffers=media::shared_buffer_budget().used();
        const auto start=std::chrono::steady_clock::now();
        std::uint64_t iterations{},baseline_rss{},maximum_rss{};
        double elapsed{};
        do{
            const auto result=cache.refresh_external_duplicates(library,{}, {},settings);
            verify(cache,result,count);
            require(result.generation==++iterations,"Resident generation mismatch");
            require(media::reader_handle_budget().used()==initial_handles&&media::shared_buffer_budget().used()==initial_buffers,
                "Resident resource reservation leak");
            if(iterations%10==0)cache.verify_database();
            const auto current=rss();maximum_rss=std::max(maximum_rss,current);
            if(iterations==1)baseline_rss=current;
            require(current<=256ull*1024*1024&&current<=baseline_rss+64ull*1024*1024,"Resident memory gate exceeded");
            elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
            std::cout<<"{\"iteration\":"<<iterations<<",\"elapsed_seconds\":"<<elapsed
                <<",\"generation\":"<<result.generation<<",\"files\":"<<count
                <<",\"groups\":"<<result.groups<<",\"members\":"<<result.members
                <<",\"rss_bytes\":"<<current<<",\"queue_input_peak\":"<<result.queued_input_bytes
                <<",\"queue_result_peak\":"<<result.queued_result_bytes<<"}"<<std::endl;
        }while(elapsed<duration||iterations<2);
        cache.verify_database();
        std::cout<<"{\"completed\":true,\"iterations\":"<<iterations
            <<",\"actual_seconds\":"<<elapsed<<",\"maximum_sampled_rss\":"<<maximum_rss<<"}"<<std::endl;
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
