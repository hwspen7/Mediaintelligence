// Test executable only: replace ordinary C++ allocation to inject one
// deterministic failure at each observed calling-thread allocation position.
#include "storage_engine/file_reader.hpp"
#include "execution_runtime/resource_budget.hpp"
#include "similarity_search/feature_vector.hpp"
#include "execution_runtime/bounded_queue.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <new>
#include <stdexcept>
#include <vector>

namespace {
thread_local bool measuring=false;
thread_local std::size_t visits{},failure_at{};
thread_local bool injected=false;
void* allocation(std::size_t size){
    if(measuring){
        ++visits;
        if(failure_at&&visits==failure_at){injected=true;throw std::bad_alloc{};}
    }
    if(auto* memory=std::malloc(size?size:1))return memory;
    throw std::bad_alloc{};
}
struct SweepScope{
    explicit SweepScope(std::size_t at){visits=0;failure_at=at;injected=false;measuring=true;}
    ~SweepScope(){measuring=false;failure_at=0;}
};
}
// This replacement deliberately excludes aligned allocation and C allocation
// inside SQLite, crypto and OS libraries. It is not linked into the app.
void* operator new(std::size_t size){return allocation(size);}
void* operator new[](std::size_t size){return allocation(size);}
void operator delete(void* memory) noexcept{std::free(memory);}
void operator delete[](void* memory) noexcept{std::free(memory);}
void operator delete(void* memory,std::size_t) noexcept{std::free(memory);}
void operator delete[](void* memory,std::size_t) noexcept{std::free(memory);}
namespace {
namespace fs=std::filesystem;
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class Operation,class Verify>std::size_t sweep(Operation operation,Verify verify){
    std::size_t count{};
    {SweepScope scope(0);operation();count=visits;}
    require(count>0&&count<=4096,"Invalid allocation sweep size");
    std::size_t hits{};
    for(std::size_t position=1;position<=count;++position){
        bool rejected=false;
        {
            SweepScope scope(position);
            try{operation();}
            catch(const std::exception&){rejected=true;}
        }
        // Allocations may vary due to caching, and a library may handle a
        // failure internally. Reject unrelated exceptions and verify state
        // regardless of whether the operation succeeded or failed.
        require(!rejected||injected,"Unrelated failure during allocation sweep");
        if(injected)++hits;
        verify();
    }
    require(hits>0,"Allocation failure never exercised");
    return hits;
}
struct Fixture{
    fs::path root;
    Fixture(){
        root=fs::temp_directory_path()/("media-allocation-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(root),"Create allocation test fixture");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(root,ec);}
};
}
int main(){
    try{
        Fixture fixture;
        const auto path=fixture.root/"sample.jpg";
        {std::ofstream out(path,std::ios::binary);out<<std::string(600000,'a');out.close();require(static_cast<bool>(out),"Write fixture");}
        const auto reference=media::fingerprint(path);
        const auto handles=media::reader_handle_budget().used();
        const auto buffers=media::shared_buffer_budget().used();
        const auto verify_file=[&]{
            require(media::reader_handle_budget().used()==handles&&media::shared_buffer_budget().used()==buffers,
                "Allocation failure leaked resource reservation");
            require(media::fingerprint(path).sha256==reference.sha256,"Allocation failure altered media or broke reader");
        };
        const auto hash_hits=sweep([&]{
            require(media::fingerprint(path).sha256==reference.sha256,"Hash mismatch during allocation sweep");
        },verify_file);
        const media::FeatureKey key{std::string(64,'a'),"rgb",4};
        const std::vector<float> input{1,2,3,4};
        const auto expected=media::encode_feature(key,input);
        const auto feature_hits=sweep([&]{
            const auto encoded=media::encode_feature(key,input);
            require(encoded==expected&&media::decode_feature(key,encoded)==input,"Feature mismatch during allocation sweep");
        },[&]{require(media::decode_feature(key,expected)==input,"Feature recovery failed");});
        const auto queue_hits=sweep([&]{
            media::BoundedQueue<std::string> queue(16,65536);
            for(int i=0;i<8;++i)require(queue.push(std::string(512,'q'),{},512),"Queue fixture push failed");
            queue.close();
            for(int i=0;i<8;++i){const auto item=queue.pop();require(item&&item->size()==512,"Queue fixture pop failed");}
            require(!queue.pop(),"Queue did not drain");
        },verify_file);
        std::cout<<"Allocation fault positions: hash="<<hash_hits<<" feature="<<feature_hits<<" queue="<<queue_hits<<'\n';
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
