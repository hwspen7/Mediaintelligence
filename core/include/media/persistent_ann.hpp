#pragma once
#include "media/fingerprint_cache.hpp"
namespace media {
struct PersistentGraphUpdate {std::size_t inserted{},retained{},removed{};};
// Private workspace SQLite graph, portable vectors and adjacency rows.
// Never loads native HNSW binary state. Every hit is a retrieval hint.
class PersistentGraphIndex {
public:
    PersistentGraphIndex(const std::filesystem::path& database,const FeatureKey& key);
    ~PersistentGraphIndex();
    PersistentGraphIndex(const PersistentGraphIndex&)=delete;
    PersistentGraphIndex& operator=(const PersistentGraphIndex&)=delete;
    [[nodiscard]] bool insert(const FeatureRecord& record,std::stop_token stop={});
    [[nodiscard]] bool erase(const std::string& digest,std::stop_token stop={});
    // Atomic membership synchronization for bounded review snapshots.
    [[nodiscard]] PersistentGraphUpdate synchronize(std::span<const FeatureRecord> records,std::stop_token stop={});
    [[nodiscard]] std::vector<FeatureMatch> search(std::span<const float> query,
        std::size_t k=32,std::size_t exploration=256,std::stop_token stop={}) const;
    [[nodiscard]] std::uint64_t size() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
