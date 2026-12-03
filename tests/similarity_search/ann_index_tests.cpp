#include "similarity_search/ann_index.hpp"
#include "similarity_search/sharded_ann.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <set>
#include <stdexcept>
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F>void reject(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,"Invalid ANN request accepted");}
std::string id(unsigned n){
    constexpr char hex[]="0123456789abcdef";
    std::string result(64,'0');
    for(unsigned i=0;i<8;++i){result[63-i]=hex[n&15u];n>>=4;}
    return result;
}
}
int main(){
    try{
        constexpr unsigned count=4096,dim=64,k=10;
        const media::FeatureKey key{std::string(64,'a'),"fixture",dim};
        media::ApproximateFeatureIndex index(key,count,64*1024*1024);
        std::mt19937 generator(1729);
        std::vector<media::FeatureRecord> records;
        for(unsigned n=0;n<count;++n){
            std::vector<float> values(dim);
            for(auto& value:values)value=static_cast<float>(generator()%20001u)/10000-1;
            records.push_back({id(n),values});index.add(records.back());
        }
        require(index.size()==count,"ANN cardinality mismatch");
        reject([&]{index.add(records.front());});
        unsigned matched{},expected{};
        for(unsigned n=0;n<64;++n){
            auto query=records[n*53].values;
            for(auto& value:query)value+=static_cast<float>(generator()%101u)/1000-.05f;
            std::vector<media::FeatureMatch> exact;
            for(const auto& record:records)exact.push_back({record.content_sha256,media::cosine_similarity(query,record.values)});
            std::sort(exact.begin(),exact.end(),[](const auto& a,const auto& b){
                return a.similarity!=b.similarity?a.similarity>b.similarity:a.content_sha256<b.content_sha256;
            });
            const auto result=index.search(query,k,64,256);
            require(result.size()==k,"ANN result count");
            std::set<std::string> expected_ids;
            for(unsigned i=0;i<k;++i)expected_ids.insert(exact[i].content_sha256);
            for(const auto& item:result)if(expected_ids.contains(item.content_sha256))++matched;
            expected+=k;
            require(result.front().content_sha256==records[n*53].content_sha256,"ANN missed nearest planted record");
        }
        const auto recall=static_cast<double>(matched)/expected;
        std::cout<<"ANN recall@10: "<<recall<<" ("<<matched<<"/"<<expected<<")\n";
        require(recall>=.95,"ANN recall gate failed");
        reject([&]{static_cast<void>(index.search(std::vector<float>(dim),k,64,256));});
        reject([&]{media::ApproximateFeatureIndex invalid(key,count,1);});
        const auto small=std::span(records).first(129);
        const auto sharded=media::search_sharded(key,small,5,32);
        require(sharded.shards==5&&sharded.peak_shard_records==32,"Shard bounds");
        for(std::size_t i=0;i<small.size();++i){
            std::vector<media::FeatureMatch> exact;
            for(std::size_t j=0;j<small.size();++j)if(i!=j)
                exact.push_back({small[j].content_sha256,media::cosine_similarity(small[i].values,small[j].values)});
            std::sort(exact.begin(),exact.end(),[](const auto& a,const auto& b){
                return a.similarity!=b.similarity?a.similarity>b.similarity:a.content_sha256<b.content_sha256;
            });
            require(sharded.matches[i].size()==5,"Global shard result count");
            for(std::size_t j=0;j<5;++j)
                require(sharded.matches[i][j].content_sha256==exact[j].content_sha256,"Cross-shard top-k mismatch");
        }
        std::stop_source cancelled;cancelled.request_stop();
        reject([&]{static_cast<void>(media::search_sharded(key,small,5,32,cancelled.get_token()));});
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
