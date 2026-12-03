#include "similarity_search/persistent_ann.hpp"
#include "system_security/private_workspace.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <random>
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void reject(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("Invalid graph operation accepted");}
std::string id(unsigned n){
    constexpr char hex[]="0123456789abcdef";
    std::string result(64,'0');
    for(unsigned i=0;i<8;++i){result[63-i]=hex[n&15u];n>>=4;}
    return result;
}
struct Workspace{
    std::filesystem::path path=media::create_private_workspace(std::filesystem::temp_directory_path()/
        ("media-persisted-ann-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
    ~Workspace(){std::error_code e;std::filesystem::remove_all(path,e);}
};
}
int main(){
    try{
        Workspace workspace;
        auto directory=workspace.path;
#ifdef _WIN32
        // Exercise a graph and its sidecars beyond MAX_PATH, including reopen.
        while(directory.native().size()<290)
            directory=media::create_private_workspace(directory/"nested-graph-qualification-0123456789");
#endif
        const auto path=directory/"graph.sqlite";
        const media::FeatureKey key{std::string(64,'a'),"persisted-fixture",16};
        std::vector<media::FeatureRecord> records;
        std::mt19937 rng(20261201);
        for(unsigned i=0;i<80;++i){
            std::vector<float> v(16);
            for(auto& x:v)x=static_cast<float>(rng()%2001)/1000.f-1.f;
            records.push_back({id(i),v});
        }
        std::vector<media::FeatureMatch> reference;
        {
            media::PersistentGraphIndex graph(path,key);
            const auto first=graph.synchronize(records);
            require(first.inserted==80&&first.retained==0&&first.removed==0,"Cold graph publication");
            require(graph.size()==80,"Graph node count");
            std::size_t hits{},total{};
            for(std::size_t i=0;i<16;++i){
                const auto result=graph.search(records[i].values,10,128);
                std::vector<media::FeatureMatch> expected;
                for(const auto& record:records)expected.push_back({record.content_sha256,
                    media::cosine_similarity(records[i].values,record.values)});
                std::sort(expected.begin(),expected.end(),[](const auto& a,const auto& b){
                    return a.similarity!=b.similarity?a.similarity>b.similarity:a.content_sha256<b.content_sha256;
                });
                require(result.size()==10&&result.front().content_sha256==records[i].content_sha256,"Graph planted nearest");
                for(const auto& hit:result)
                    if(std::find_if(expected.begin(),expected.begin()+10,[&](const auto& e){return e.content_sha256==hit.content_sha256;})!=expected.begin()+10)++hits;
                total+=10;
            }
            std::cout<<"Persisted graph recall@10: "<<static_cast<double>(hits)/static_cast<double>(total)<<" ("<<hits<<"/"<<total<<")\n";
            require(hits*100>=total*95,"Persisted graph recall gate");
            reference=graph.search(records[10].values,10,128);
            auto invalid=records[10];invalid.values[0]+=1;
            reject([&]{static_cast<void>(graph.insert(invalid));});
            std::stop_source stop;stop.request_stop();
            reject([&]{static_cast<void>(graph.synchronize(std::span(records).first(5),stop.get_token()));});
            require(graph.size()==80,"Cancelled graph changed");
        }
        {
            media::PersistentGraphIndex graph(path,key);
            const auto result=graph.search(records[10].values,10,128);
            require(result.size()==reference.size(),"Reopen count");
            for(std::size_t i=0;i<result.size();++i)
                require(result[i].content_sha256==reference[i].content_sha256&&result[i].similarity==reference[i].similarity,"Reopen graph parity");
            std::size_t supplied{};
            const auto updated=graph.synchronize_stream([&](const media::PersistentGraphIndex::Emitter& emit){
                for(std::size_t i=1;i<records.size();++i)emit(records[i].content_sha256,[&]{++supplied;return records[i].values;});
                emit(id(100),[&]{++supplied;return records[0].values;});
            });
            require(updated.inserted==1&&updated.retained==79&&updated.removed==1&&supplied==1&&graph.size()==80,
                "Incremental streaming graph synchronization");
            require(!graph.load(id(0))&&graph.load(id(100)).has_value(),"Graph membership update");
            reject([&]{
                static_cast<void>(graph.synchronize_stream([&](const media::PersistentGraphIndex::Emitter& emit){
                    emit(id(101),[&]{return records[0].values;});
                    throw std::runtime_error("Injected scan failure");
                }));
            });
            require(graph.size()==80&&!graph.load(id(101))&&graph.load(id(100)).has_value(),"Streaming rollback");
            require(graph.erase(id(100))&&!graph.erase(id(100))&&graph.size()==79,"Durable deletion");
        }
        {media::PersistentGraphIndex graph(path,key);require(graph.size()==79&&!graph.load(id(100)),"Deletion persists");}
        auto incompatible=key;incompatible.preprocessing="other";
        reject([&]{media::PersistentGraphIndex graph(path,incompatible);});
        std::cout<<"Persisted graph transaction, reopen and incremental tests passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
