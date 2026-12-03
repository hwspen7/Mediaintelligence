#pragma once
#include "similarity_search/ann_index.hpp"
#include <algorithm>
#include <set>
namespace media {
// One reconstructed HNSW graph at a time; caller owns the immutable
// membership snapshot. Persistent feature payloads remain in SQLite.
// No deserialization of untrusted HNSW binary structures.
struct ShardedAnnResult {
    std::vector<std::vector<FeatureMatch>> matches;
    std::size_t shards{},peak_shard_records{};
};
inline ShardedAnnResult search_sharded(const FeatureKey& key,std::span<const FeatureRecord> records,
    std::size_t k=32,std::size_t shard_size=512,std::stop_token stop={}){
    validate_feature_key(key);
    if(!shard_size||shard_size>4096||!k||k>128||records.size()>20000||
       records.size()*k>1000000)throw std::invalid_argument("Sharded ANN budget");
    std::set<std::string> ids;
    for(const auto& r:records){
        if(stop.stop_requested())throw Cancelled{};
        if(r.values.size()!=key.dimensions||!ids.insert(r.content_sha256).second)
            throw std::invalid_argument("Invalid shard membership");
        validate_feature_key({r.content_sha256,"content",1});
        static_cast<void>(normalize_feature(r.values));
    }
    ShardedAnnResult out;out.matches.resize(records.size());
    const auto order=[](const FeatureMatch& a,const FeatureMatch& b){
        return a.similarity!=b.similarity?a.similarity>b.similarity:a.content_sha256<b.content_sha256;
    };
    for(std::size_t offset=0;offset<records.size();offset+=shard_size){
        if(stop.stop_requested())throw Cancelled{};
        const auto count=std::min(shard_size,records.size()-offset);
        ApproximateFeatureIndex index(key,count,256u*1024u*1024u);
        ++out.shards;out.peak_shard_records=std::max(out.peak_shard_records,count);
        for(std::size_t j=0;j<count;++j)index.add(records[offset+j]);
        for(std::size_t i=0;i<records.size();++i){
            if(stop.stop_requested())throw Cancelled{};
            auto hits=index.search(records[i].values,k+1,std::max<std::size_t>(64,k+1),std::max<std::size_t>(128,k+1));
            auto& merged=out.matches[i];
            for(auto& hit:hits)if(hit.content_sha256!=records[i].content_sha256)merged.push_back(std::move(hit));
            std::sort(merged.begin(),merged.end(),order);
            if(merged.size()>k)merged.resize(k);
        }
    }
    return out;
}
}
