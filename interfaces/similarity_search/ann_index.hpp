#pragma once
#include "similarity_search/fingerprint_cache.hpp"
namespace media {
// Optional HNSWlib candidate index. Every returned candidate is reranked
// with the validated full vector. Missing ANN neighbors are possible.
// The index is reconstructible and never authorizes a media mutation.
class ApproximateFeatureIndex {
public:
    ApproximateFeatureIndex(FeatureKey key,std::size_t capacity,std::size_t payload_budget);
    ~ApproximateFeatureIndex();
    ApproximateFeatureIndex(const ApproximateFeatureIndex&)=delete;
    ApproximateFeatureIndex& operator=(const ApproximateFeatureIndex&)=delete;
    void add(const FeatureRecord& record);
    [[nodiscard]] std::vector<FeatureMatch> search(std::span<const float> query,std::size_t k,
        std::size_t candidates,std::size_t exploration);
    [[nodiscard]] std::size_t size() const noexcept;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
