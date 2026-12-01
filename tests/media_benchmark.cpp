#include "media/duplicates.hpp"
#include "media/fingerprint_cache.hpp"
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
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
}
int main(int argc,char** argv){
    try{
        unsigned count=512;
        if(argc==2){
            const std::string_view arg(argv[1]);
            const auto p=std::from_chars(arg.data(),arg.data()+arg.size(),count);
            if(p.ec!=std::errc{}||p.ptr!=arg.data()+arg.size()||count<2||count>1000000||count%2)
                throw std::invalid_argument("Benchmark count must be even and between 2 and 1000000");
        }else if(argc!=1)throw std::invalid_argument("Usage: media_benchmark [file-count]");
        Fixture fixture;
        const auto library=fixture.path/"library";
        fs::create_directory(library);
        for(unsigned i=0;i<count;++i){
            const auto directory=library/std::to_string(i/256);
            fs::create_directory(directory);
            std::ofstream out(directory/(std::to_string(i)+".jpg"),std::ios::binary);
            out<<std::to_string(i/2)<<std::string(1024,'x');
            out.close();
            if(!out)throw std::runtime_error("Benchmark fixture write failed");
        }
        auto start=std::chrono::steady_clock::now();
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
        if(!cold.complete()||!warm.complete()||cold.groups.size()!=count/2||
           warm.groups.size()!=count/2||warm.cache_hits!=count)
            throw std::runtime_error("Benchmark accuracy mismatch");
        std::cout<<"{\"files\":"<<count<<",\"groups\":"<<warm.groups.size()
                 <<",\"scan_seconds\":"<<scan_seconds<<",\"index_seconds\":"<<index_seconds
                 <<",\"cold_seconds\":"<<cold_seconds<<",\"warm_seconds\":"<<warm_seconds
                 <<",\"cache_hits\":"<<warm.cache_hits<<"}\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
