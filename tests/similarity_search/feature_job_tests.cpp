#include "similarity_search/fingerprint_cache.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid job operation succeeded");}
struct Fixture{
    fs::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        for(int i=0;i<100;++i){
            auto p=fs::temp_directory_path()/("media-job-"+std::to_string(seed)+"-"+std::to_string(i));
            if(fs::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("Fixture unavailable");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
}
int main(){
    try{
        Fixture f;
        const auto db=f.path/"jobs.sqlite";
        const std::string a(64,'1'),b(64,'2'),c(64,'3');
        const media::FeatureJob job{std::string(32,'a'),{std::string(64,'b'),"rgb",3},{a,b,c}};
        const std::vector<media::FeatureRecord> first{{a,{1,0,0}}},rest{{b,{0,1,0}},{c,{0,0,1}}};
        {
            media::FingerprintCache cache(db);
            cache.create_feature_job(job);
            rejects([&]{cache.create_feature_job(job);});
            require(cache.resume_feature_job(job).completed==0,"New job cursor");
            auto wrong=job;wrong.inputs[1]=std::string(64,'4');
            rejects([&]{static_cast<void>(cache.resume_feature_job(wrong));});
            rejects([&]{static_cast<void>(cache.commit_feature_job_chunk(job,0,rest,36));});
            require(cache.commit_feature_job_chunk(job,0,first,36).completed==1,"Initial chunk");
            rejects([&]{static_cast<void>(cache.commit_feature_job_chunk(job,0,first,36));});
            rejects([&]{static_cast<void>(cache.commit_feature_job_chunk(job,1,rest,24));});
            require(cache.resume_feature_job(job).completed==1&&!cache.load_feature(b,job.key)&&
                    !cache.load_feature(c,job.key),"Quota failure advanced cursor or committed data");
        }
        {
            media::FingerprintCache cache(db);
            require(cache.resume_feature_job(job).completed==1,"Durable cursor lost");
            std::stop_source stop;stop.request_stop();
            rejects([&]{static_cast<void>(cache.commit_feature_job_chunk(job,1,rest,36,stop.get_token()));});
            require(cache.resume_feature_job(job).completed==1,"Cancellation advanced cursor");
            require(cache.commit_feature_job_chunk(job,1,rest,36).finished(),"Resume completion");
            require(cache.resume_feature_job(job).finished(),"Completed job not persistent");
            require(cache.prune_features(job.key,1)==1,"Prune fixture");
            rejects([&]{static_cast<void>(cache.resume_feature_job(job));});
            cache.verify_database();
        }
        std::cout<<"Durable feature checkpoint and atomic chunk rollback tests passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
