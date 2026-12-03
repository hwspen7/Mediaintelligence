#include "similarity_search/fingerprint_cache.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F>void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid operation succeeded");}
struct Fixture{
    fs::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        for(int i=0;i<100;++i){
            auto p=fs::temp_directory_path()/("media-search-"+std::to_string(seed)+"-"+std::to_string(i));
            if(fs::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("Cannot create fixture");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
}
int main(){
    try{
        Fixture f;
        const auto db=f.path/"features.sqlite";
        const media::FeatureKey key{std::string(64,'a'),"rgb",3},other{std::string(64,'b'),"rgb",3};
        const std::string a(64,'1'),b(64,'2'),c(64,'3'),d(64,'4');
        const std::vector<media::FeatureRecord> rows{{b,{1,0,0}},{a,{2,0,0}},{c,{0,1,0}},{d,{-1,0,0}}};
        const std::array<float,3> query{1,0,0};
        {
            media::FingerprintCache cache(db);
            rejects([&]{cache.store_features(key,rows,36);});
            require(cache.database_usage().feature_payload_bytes==0,"Quota failure committed partial batch");
            cache.store_features(key,rows,48);
            cache.store_features(key,rows,48);
            require(cache.database_usage().feature_payload_bytes==48,"Replacement changed quota");
            const auto top=cache.search_features(key,query,3);
            require(top.size()==3&&top[0].content_sha256==a&&top[1].content_sha256==b&&
                    top[2].content_sha256==c&&top[0].similarity==1&&top[2].similarity==0,
                    "Top-k ordering or score mismatch");
            require(cache.search_features(other,query,3).empty(),"Incompatible model returned");
            std::stop_source stop;stop.request_stop();
            rejects([&]{cache.store_features(key,rows,48,stop.get_token());});
            rejects([&]{static_cast<void>(cache.search_features(key,query,3,stop.get_token()));});
            auto invalid=rows;invalid.back().values={0,0,0};
            rejects([&]{cache.store_features(other,invalid,1024);});
            require(cache.search_features(other,query,3).empty(),"Invalid batch published");
            auto repeated=rows;repeated.push_back(rows.front());
            rejects([&]{cache.store_features(key,repeated,1024);});
            const auto checkpoint=cache.checkpoint_database();
            require(checkpoint.log_frames>=checkpoint.checkpointed_frames,"Invalid checkpoint");
            cache.compact_database();
            cache.verify_database();
            const auto pages=cache.database_usage().allocated_pages;
            require(cache.set_database_page_limit(pages)==pages,"Page quota not set");
            const media::FeatureKey wide{std::string(64,'c'),"rgb",65536};
            const std::vector<media::FeatureRecord> large{{a,std::vector<float>(65536,1.0f)}};
            bool full=false;
            try{cache.store_features(wide,large,1024*1024);}
            catch(const media::DatabaseError& e){full=e.storage_full();}
            require(full,"SQLite did not report SQLITE_FULL");
            require(cache.database_usage().feature_payload_bytes==48&&
                    !cache.load_feature(a,wide).has_value(),"SQLITE_FULL published partial data");
            static_cast<void>(cache.set_database_page_limit(pages+1024));
            cache.store_features(wide,large,1024*1024);
            require(cache.load_feature(a,wide).has_value(),"Recovery after SQLITE_FULL failed");
            require(cache.prune_features(wide,1)==1,"Temporary wide feature not pruned");
        }
        {
            media::FingerprintCache cache(db);
            const auto all=cache.search_features(key,query,10);
            require(all.size()==4&&all.back().content_sha256==d&&all.back().similarity==-1,
                    "Persistence or negative similarity mismatch");
            require(cache.prune_features(key,2)==2,"Prune count mismatch");
            require(cache.database_usage().feature_payload_bytes==24,"Prune accounting");
            cache.compact_database();
            require(cache.search_features(key,query,10).size()==2,"Compaction lost data");
        }
        std::cout<<"Atomic feature batches, quotas, exact top-k and database maintenance passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
