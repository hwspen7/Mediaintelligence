#include "similarity_search/feature_vector.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace media {
namespace {
double norm_squared(std::span<const float> v) {
    if (v.empty() || v.size() > max_feature_dimensions)
        throw std::invalid_argument("Invalid feature dimension");
    double sum{};
    for (const auto x : v) {
        if (!std::isfinite(x)) throw std::invalid_argument("Nonfinite feature value");
        const auto d = static_cast<double>(x);
        sum += d*d;
    }
    if (!(sum > 0) || !std::isfinite(sum)) throw std::invalid_argument("Invalid feature norm");
    return sum;
}
}
void validate_feature_key(const FeatureKey& k) {
    if (k.model_sha256.size() != 64 || !std::ranges::all_of(k.model_sha256, [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        }) || k.preprocessing.empty() || k.preprocessing.size() > 128 ||
        !std::ranges::all_of(k.preprocessing, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        }) || !k.dimensions || k.dimensions > max_feature_dimensions)
        throw std::invalid_argument("Invalid feature compatibility key");
}
std::vector<float> normalize_feature(std::span<const float> v) {
    const auto norm = std::sqrt(norm_squared(v));
    std::vector<float> result;
    result.reserve(v.size());
    for (const auto x : v) result.push_back(static_cast<float>(static_cast<double>(x)/norm));
    return result;
}
double cosine_similarity(std::span<const float> a, std::span<const float> b) {
    if (a.size() != b.size()) throw std::invalid_argument("Feature dimension mismatch");
    const auto na = std::sqrt(norm_squared(a)), nb = std::sqrt(norm_squared(b));
    double dot{};
    for (std::size_t i=0;i<a.size();++i) dot += (static_cast<double>(a[i])/na)*(static_cast<double>(b[i])/nb);
    return std::clamp(dot, -1.0, 1.0);
}
std::string encode_feature(const FeatureKey& key, std::span<const float> values) {
    static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559);
    validate_feature_key(key);
    if (values.size()!=key.dimensions) throw std::invalid_argument("Feature dimension mismatch");
    static_cast<void>(norm_squared(values));
    std::string result;
    result.reserve(values.size()*4);
    for (const auto v:values) {
        const auto bits=std::bit_cast<std::uint32_t>(v);
        for (unsigned j=0;j<4;++j) result.push_back(static_cast<char>((bits>>(8*j))&255u));
    }
    return result;
}
std::vector<float> decode_feature(const FeatureKey& key, std::string_view payload) {
    validate_feature_key(key);
    if (payload.size()!=key.dimensions*4) throw std::invalid_argument("Invalid feature payload length");
    std::vector<float> values;
    values.reserve(key.dimensions);
    for (std::size_t i=0;i<payload.size();i+=4) {
        std::uint32_t bits{};
        for (unsigned j=0;j<4;++j) bits |= static_cast<std::uint32_t>(
            static_cast<unsigned char>(payload[i+j]))<<(8*j);
        values.push_back(std::bit_cast<float>(bits));
    }
    static_cast<void>(norm_squared(values));
    return values;
}
}
