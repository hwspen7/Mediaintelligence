#pragma once
#include "similarity_search/fingerprint_cache.hpp"
#include <functional>
namespace media {
struct PersistentGraphUpdate {std::size_t inserted{},retained{},removed{};};
// Private workspace SQLite graph, portable vectors and adjacency rows.
// Never loads native HNSW binary state. Every hit is a retrieval hint.
class PersistentGraphIndex {
public:
    PersistentGraphIndex(const std::filesystem::path& database,const FeatureKey& key,std::uint64_t page_limit=262144);
    ~PersistentGraphIndex();
    PersistentGraphIndex(const PersistentGraphIndex&)=delete;
    PersistentGraphIndex& operator=(const PersistentGraphIndex&)=delete;
    [[nodiscard]] bool insert(const FeatureRecord& record,std::stop_token stop={});
    [[nodiscard]] bool erase(const std::string& digest,std::stop_token stop={});
    // Atomic membership synchronization for bounded review snapshots.
    [[nodiscard]] PersistentGraphUpdate synchronize(std::span<const FeatureRecord> records,std::stop_token stop={});
    using Supplier=std::function<std::vector<float>()>;
    using Emitter=std::function<void(const std::string&,const Supplier&)>;
    // The producer runs synchronously inside the transaction and must not
    // reenter the graph. Existing nodes skip the inference supplier.
    [[nodiscard]] PersistentGraphUpdate synchronize_stream(const std::function<void(const Emitter&)>& producer,
        std::stop_token stop={});
    [[nodiscard]] std::optional<std::vector<float>> load(const std::string& digest) const;
    [[nodiscard]] std::vector<FeatureMatch> search(std::span<const float> query,
        std::size_t k=32,std::size_t exploration=256,std::stop_token stop={}) const;
    [[nodiscard]] std::uint64_t size() const;
    [[nodiscard]] std::uint64_t data_version() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
