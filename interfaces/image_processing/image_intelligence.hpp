#pragma once
#include "image_processing/visual_features.hpp"
#include "similarity_search/fingerprint_cache.hpp"
#include <functional>
namespace media {
// The visitor runs synchronously while the stable source handle and buffer
// reservation are held. Pixel views must not escape the callback.
using ImagePixelVisitor=std::function<void(RgbView,const std::string&,const std::string&)>;
void visit_image_pixels(const std::filesystem::path& workspace,const std::filesystem::path& source,
    const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const ImagePixelVisitor& visitor,std::stop_token stop={},WorkerLimits limits={},bool color_managed=false,bool analysis_color=false);
struct ImageObservation {
    ImageSignature signature;
    std::string source_sha256;
    bool feature_cache_hit{};
};
// An explicit digest-pinned worker is required on Windows. Linux uses only
// the existing strict bounded BMP parser, not a general-purpose codec.
[[nodiscard]] ImageObservation observe_image(const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker={},
    const ArtifactExpectation& artifact={},std::stop_token stop={},WorkerLimits limits={});
}
