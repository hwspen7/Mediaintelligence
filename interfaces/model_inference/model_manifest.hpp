#pragma once
#include "system_security/integrity.hpp"
#include <array>
namespace media {
// Pinned P-256 public key and IEEE P1363 raw r||s signature.
// The trust anchor must be distributed independently of the model files.
using ModelPublicKey = std::array<std::uint8_t,64>;
using ModelSignature = std::array<std::uint8_t,64>;
struct ModelManifest {
    ArtifactExpectation artifact;
    std::string profile;
    ModelSignature signature{};
};
void verify_model_manifest(const ModelManifest& manifest,const ModelPublicKey& trusted_key);
[[nodiscard]] Fingerprint verify_signed_model(const std::filesystem::path& path,
    const ModelManifest& manifest,const ModelPublicKey& trusted_key,std::stop_token stop={});
}
