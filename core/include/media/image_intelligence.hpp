#pragma once
#include "media/visual_features.hpp"
#include "media/fingerprint_cache.hpp"
namespace media {
struct ImageObservation {
    ImageSignature signature;
    std::string source_sha256;
    bool feature_cache_hit{};
};
// An explicit digest-pinned worker is required on Windows. Linux uses only
// the existing strict bounded BMP parser, not a general-purpose codec.
[[nodiscard]] ImageObservation observe_image(const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker={},
    const ArtifactExpectation& artifact={},std::stop_token stop={});
}
