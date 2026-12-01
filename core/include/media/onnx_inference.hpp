#pragma once
#include "media/integrity.hpp"
#include "media/feature_vector.hpp"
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
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
