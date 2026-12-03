#pragma once
#include "system_security/integrity.hpp"
#include "similarity_search/feature_vector.hpp"
#include "image_processing/image_preprocess.hpp"
#include "image_processing/image_detail.hpp"
#include "image_processing/perceptual_image.hpp"
#include "image_processing/local_geometry.hpp"
#include "system_security/worker_containment.hpp"
namespace media {
// Only built with an explicitly provisioned ONNX Runtime CPU SDK.
// Models must originate in the trusted offline export/signing workflow.
// Digest pinning is not a sandbox for arbitrary third-party model graphs.
class CpuEmbeddingModel {
public:
    CpuEmbeddingModel(const std::filesystem::path& model,const ArtifactExpectation& expected,
        std::size_t dimensions,unsigned threads=1);
    ~CpuEmbeddingModel();
    CpuEmbeddingModel(const CpuEmbeddingModel&)=delete;
    CpuEmbeddingModel& operator=(const CpuEmbeddingModel&)=delete;
    // Exactly one preprocessed NCHW float32 image, shape [1,3,224,224].
    [[nodiscard]] std::vector<float> infer(std::span<const float> input);
    [[nodiscard]] FeatureKey feature_key() const;
    [[nodiscard]] FeatureKey rgb_feature_key() const;
    [[nodiscard]] std::vector<float> infer_rgb(RgbView image,std::stop_token stop={});
private:
    struct State;
    std::unique_ptr<State> state_;
};
struct EmbeddingObservation {
    std::string source_sha256,pixel_sha256,sample_domain;
    AlphaEvidence alpha;
    FeatureKey key;
    std::vector<float> values;
    ImageSignature spatial;
    ImageDetail detail;
    PerceptualImage perceptual;
    LocalFeatures local;
    FeatureKey secondary_key;
    std::vector<float> secondary_values;
    bool cache_hit{},secondary_cache_hit{};
};
// Read-only decoded pixels -> versioned preprocessing -> CPU inference ->
// normalized feature cache. Never authorizes media mutation.
[[nodiscard]] EmbeddingObservation observe_embedding(CpuEmbeddingModel& model,
    const std::filesystem::path& workspace,const std::filesystem::path& source,
    const std::filesystem::path& worker={},const ArtifactExpectation& artifact={},std::stop_token stop={},WorkerLimits limits={},CpuEmbeddingModel* secondary=nullptr);
}
