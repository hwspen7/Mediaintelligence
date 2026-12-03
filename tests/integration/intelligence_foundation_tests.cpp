#include "similarity_search/feature_vector.hpp"
#include "system_security/integrity.hpp"
#include "execution_runtime/task_lifecycle.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F> void reject(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,"Invalid operation accepted");}
struct Fixture {
    std::filesystem::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        for(int i=0;i<100;++i){
            auto p=std::filesystem::temp_directory_path()/("media-integrity-"+std::to_string(seed)+"-"+std::to_string(i));
            if(std::filesystem::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("Fixture creation failed");
    }
    ~Fixture(){std::error_code ec;std::filesystem::remove_all(path,ec);}
};
}
int main(){
    try{
        const media::FeatureKey key{std::string(64,'a'),"rgb-normalized",3};
        const std::array<float,3> a{3,4,0},b{-3,-4,0},c{0,0,1};
        const auto unit=media::normalize_feature(a);
        require(std::abs(unit[0]-0.6f)<1e-6f,"Normalization mismatch");
        require(std::abs(media::cosine_similarity(a,b)+1)<1e-12,"Negative cosine mismatch");
        require(media::cosine_similarity(a,c)==0,"Orthogonal cosine mismatch");
        const auto payload=media::encode_feature(key,a);
        require(media::decode_feature(key,payload)==std::vector<float>(a.begin(),a.end()),"Feature round trip");
        reject([&]{static_cast<void>(media::decode_feature(key,payload.substr(1)));});
        const std::array<float,3> zero{},inf{1,std::numeric_limits<float>::infinity(),0},
            nan{1,std::numeric_limits<float>::quiet_NaN(),0},
            large{std::numeric_limits<float>::max(),std::numeric_limits<float>::max(),0},
            tiny{std::numeric_limits<float>::denorm_min(),0,0};
        for(const auto* v:{&zero,&inf,&nan})reject([&]{static_cast<void>(media::normalize_feature(*v));});
        require(std::abs(media::cosine_similarity(large,large)-1)<1e-12,"Extreme norm overflow");
        require(media::normalize_feature(tiny)[0]==1,"Subnormal norm underflow");
        reject([&]{static_cast<void>(media::encode_feature({std::string(64,'z'),"rgb",3},a));});
        Fixture fixture;
        const auto model=fixture.path/"model.onnx";
        {std::ofstream out(model,std::ios::binary);out<<"abc";}
        const media::ArtifactExpectation expected{3,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"};
        const auto fp=media::verify_artifact(model,expected);
        require(media::audit_unchanged(model,fp),"Audit rejected unchanged artifact");
        {std::ofstream out(model,std::ios::binary);out<<"abd";}
        reject([&]{static_cast<void>(media::verify_artifact(model,expected));});
        require(!media::audit_unchanged(model,fp),"Audit missed modified artifact");
        media::TaskLifecycle task(100);
        reject([&]{task.advance(1);});task.start();
        std::jthread worker1([&]{for(int i=0;i<50;++i)task.advance(1);});
        std::jthread worker2([&]{for(int i=0;i<50;++i)task.advance(1);});
        worker1.join();worker2.join();reject([&]{task.advance(1);});
        task.pause();reject([&]{task.advance(0);});task.resume();task.finish(true);
        require(task.snapshot().phase==media::TaskPhase::succeeded,"Task completion mismatch");
        media::TaskLifecycle cancelled(10);cancelled.start();cancelled.cancel();
        require(cancelled.token().stop_requested(),"Cancellation token not signaled");
        cancelled.finish(false);
        require(cancelled.snapshot().phase==media::TaskPhase::cancelled,"Cancellation terminal state");
        std::cout<<"Numerical, artifact integrity and task lifecycle tests passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
