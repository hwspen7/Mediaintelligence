#include "similarity_search/ann_index.hpp"
#include <hnswlib/hnswlib.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <stdexcept>
namespace media {
struct ApproximateFeatureIndex::State {
    FeatureKey key;
    std::size_t capacity;
    hnswlib::InnerProductSpace space;
    hnswlib::HierarchicalNSW<float> graph;
    std::vector<FeatureRecord> records;
    std::map<std::string,std::size_t> ids;
    bool valid=true;
    std::atomic<std::size_t> published_size{0};
    std::mutex mutex;
    State(FeatureKey k,std::size_t count):key(std::move(k)),capacity(count),space(key.dimensions),
        graph(&space,count,16,200,42){
        records.reserve(capacity);
    }
};
ApproximateFeatureIndex::ApproximateFeatureIndex(FeatureKey key,std::size_t capacity,std::size_t budget){
    validate_feature_key(key);
    // Conservative accounting for duplicated float vectors and graph links.
    // Not an allocator-level RSS guarantee for the external library.
    const auto per_record=key.dimensions*sizeof(float)*2+2048;
    if(!capacity||capacity>1000000||key.dimensions>4096||capacity>budget/per_record||
       budget>1024ull*1024*1024)throw std::invalid_argument("ANN capacity exceeds policy");
    state_=std::make_unique<State>(std::move(key),capacity);
}
ApproximateFeatureIndex::~ApproximateFeatureIndex()=default;
void ApproximateFeatureIndex::add(const FeatureRecord& record){
    std::lock_guard guard(state_->mutex);
    if(!state_->valid)throw std::runtime_error("ANN index requires reconstruction");
    if(record.values.size()!=state_->key.dimensions||state_->records.size()==state_->capacity)
        throw std::invalid_argument("ANN record exceeds policy");
    validate_feature_key({record.content_sha256,"content",1});
    if(state_->ids.contains(record.content_sha256))throw std::invalid_argument("Duplicate ANN label");
    auto values=normalize_feature(record.values);
    const auto label=state_->records.size();
    try{
        state_->records.push_back(record);
        state_->ids.emplace(record.content_sha256,label);
        // Pinned HNSWlib exposes the explicit-level insertion overload.
        // -1 selects a random level. We serialize insertions and reject
        // duplicate labels above, so the unused deleted-node replacement
        // path (which triggers MSVC C4701 in the upstream header) is unnecessary.
        state_->graph.addPoint(values.data(),label,-1);
        state_->published_size.store(state_->records.size(),std::memory_order_release);
    }catch(...){
        // HNSW mutation may have partially succeeded; fail closed.
        state_->valid=false;
        throw;
    }
}
std::size_t ApproximateFeatureIndex::size() const noexcept{return state_->published_size.load(std::memory_order_acquire);}
std::vector<FeatureMatch> ApproximateFeatureIndex::search(std::span<const float> query,std::size_t k,
    std::size_t candidates,std::size_t exploration){
    std::lock_guard guard(state_->mutex);
    if(!state_->valid)throw std::runtime_error("ANN index requires reconstruction");
    if(query.size()!=state_->key.dimensions||!k||k>1024||candidates<k||candidates>4096||
       exploration<candidates||exploration>8192)throw std::invalid_argument("Invalid ANN query policy");
    auto normalized=normalize_feature(query);
    const auto count=std::min(candidates,state_->records.size());
    if(!count)return {};
    state_->graph.setEf(exploration);
    auto found=state_->graph.searchKnn(normalized.data(),count);
    std::vector<FeatureMatch> result;
    while(!found.empty()){
        const auto label=found.top().second;found.pop();
        if(label>=state_->records.size())throw std::runtime_error("ANN returned invalid label");
        const auto& record=state_->records[label];
        result.push_back({record.content_sha256,cosine_similarity(query,record.values)});
    }
    std::sort(result.begin(),result.end(),[](const FeatureMatch& a,const FeatureMatch& b){
        return a.similarity!=b.similarity?a.similarity>b.similarity:a.content_sha256<b.content_sha256;
    });
    if(result.size()>k)result.resize(k);
    return result;
}
}
