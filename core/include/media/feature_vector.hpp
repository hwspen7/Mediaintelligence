#pragma once
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace media {
inline constexpr std::size_t max_feature_dimensions = 65536;
struct FeatureKey {
    std::string model_sha256;
    std::string preprocessing;
    std::size_t dimensions{};
    bool operator==(const FeatureKey&) const = default;
};
void validate_feature_key(const FeatureKey& key);
[[nodiscard]] std::vector<float> normalize_feature(std::span<const float> values);
[[nodiscard]] double cosine_similarity(std::span<const float> a, std::span<const float> b);
// Canonical little-endian IEEE-754 binary32 payload, bound to an external key.
// Decoding validates length, finite values and nonzero norm; no native casts.
[[nodiscard]] std::string encode_feature(const FeatureKey& key, std::span<const float> values);
[[nodiscard]] std::vector<float> decode_feature(const FeatureKey& key, std::string_view payload);
}
