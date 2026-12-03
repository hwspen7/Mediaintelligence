#include "execution_runtime/io_scheduler.hpp"
#include "storage_engine/file_reader.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
#include <stdexcept>
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F>void reject(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,"Unsafe topology change accepted");}
}
int main(){
    try{
        using namespace std::chrono_literals;
        media::IoScheduler scheduler(4,1);
        const std::array<std::uint32_t,1> first{10},second{20};
        const std::array<std::uint32_t,2> spanning{10,20};
        scheduler.register_volume_disks(1,first);
        scheduler.register_volume_disks(2,first);
        scheduler.register_volume_disks(3,second);
        scheduler.register_volume_disks(4,spanning);
        const std::array<std::uint64_t,1> a{1},b{2},c{3},d{4};
        auto left=scheduler.acquire(a);
        auto independent=scheduler.acquire(c);
        require(scheduler.active()==2,"Independent disk denied");
        reject([&]{scheduler.register_volume_disks(1,second);});
        std::atomic_bool admitted{};
        std::jthread blocked([&](std::stop_token stop){
            try{auto lease=scheduler.acquire(b,stop);admitted=true;}catch(const media::Cancelled&){}
        });
        const auto deadline=std::chrono::steady_clock::now()+5s;
        while(scheduler.waiting()!=1&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
        require(scheduler.waiting()==1&&!admitted,"Shared disk admitted concurrently");
        left={};blocked.join();
        require(admitted,"Shared disk waiter did not resume");
        std::atomic_bool span_admitted{};
        std::jthread spanning_worker([&](std::stop_token stop){
            try{auto lease=scheduler.acquire(d,stop);span_admitted=true;}catch(const media::Cancelled&){}
        });
        const auto deadline2=std::chrono::steady_clock::now()+5s;
        while(scheduler.waiting()!=1&&std::chrono::steady_clock::now()<deadline2)std::this_thread::yield();
        require(scheduler.waiting()==1&&!span_admitted,"Spanning disk bypassed bound");
        independent={};spanning_worker.join();
        require(span_admitted&&scheduler.active()==0,"Spanning lease failed or leaked");
        std::cout<<"Physical disk topology admission tests passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
