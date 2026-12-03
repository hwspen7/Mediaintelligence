#include "execution_runtime/worker_budget.hpp"
#include "execution_runtime/task_lifecycle.hpp"
#include "execution_runtime/parallel.hpp"
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
namespace {
using namespace std::chrono_literals;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid admission accepted");}
}
int main(){
    try{
        media::WorkerBudget budget(4);
        {
            auto a=budget.acquire_up_to(3),b=budget.acquire_up_to(3);
            require(a.count()==3&&b.count()==1&&budget.used()==4,"Worker bound");
            rejects([&]{static_cast<void>(budget.acquire_up_to(1));});
            a=std::move(b);
            require(b.count()==0&&budget.used()==1,"Worker lease move");
        }
        require(budget.used()==0&&budget.peak()==4,"Worker lease leak");
        // Pause inside a work unit. Later units cannot begin until resume.
        media::TaskLifecycle task(100);
        std::promise<void> paused;
        auto signal=paused.get_future();
        std::atomic_uint started{};
        auto execution=std::async(std::launch::async,[&]{
            return media::parallel_for_controlled(100,1,task,[&](std::size_t index,std::stop_token){
                ++started;
                if(index==0){task.pause();paused.set_value();}
            });
        });
        if(signal.wait_for(5s)!=std::future_status::ready){task.cancel();throw std::runtime_error("Pause checkpoint missing");}
        const auto blocked=execution.wait_for(20ms);
        const auto observed=started.load();
        task.resume();
        require(execution.get()&&blocked==std::future_status::timeout&&observed==1&&
                task.snapshot().completed==100,"Pause admitted work or lost progress");
        media::TaskLifecycle cancelled(10);
        std::promise<void> waiting;
        auto ready=waiting.get_future();
        auto interrupted=std::async(std::launch::async,[&]{
            return media::parallel_for_controlled(10,1,cancelled,[&](std::size_t index,std::stop_token){
                if(index==0){cancelled.pause();waiting.set_value();}
            });
        });
        if(ready.wait_for(5s)!=std::future_status::ready){cancelled.cancel();throw std::runtime_error("Cancel checkpoint missing");}
        cancelled.cancel();
        require(!interrupted.get()&&cancelled.snapshot().phase==media::TaskPhase::cancelled,
                "Paused task failed to cancel");
        media::TaskLifecycle failed(10);
        rejects([&]{static_cast<void>(media::parallel_for_controlled(10,4,failed,
            [](std::size_t,std::stop_token){throw std::runtime_error("Injected callback failure");}));});
        require(failed.snapshot().phase==media::TaskPhase::failed,"Failure state missing");
        require(media::shared_worker_budget().used()==0,"Global worker capacity leaked");
        std::cout<<"Controlled execution and global native thread budget tests passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
