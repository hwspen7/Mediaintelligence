#include "media/integrity.hpp"
#include <algorithm>
#include <stdexcept>

namespace media {
Fingerprint verify_artifact(const std::filesystem::path& file,
                            const ArtifactExpectation& expected, std::stop_token stop) {
    if (!expected.bytes || expected.sha256.size()!=64 ||
        !std::ranges::all_of(expected.sha256, [](char c) {
            return (c>='0'&&c<='9') || (c>='a'&&c<='f');
        })) throw std::invalid_argument("Invalid artifact expectation");
    if (stop.stop_requested()) throw Cancelled{};
    FileReader reader(file);
    const auto before=reader.identity();
    if (before.size!=expected.bytes) throw std::runtime_error("Artifact size mismatch");
    const auto result=fingerprint(file,stop);
    if (result.identity!=before || reader.identity()!=before || result.sha256!=expected.sha256)
        throw std::runtime_error("Artifact identity or digest mismatch");
    return result;
}
bool audit_unchanged(const std::filesystem::path& file,const Fingerprint& expected,std::stop_token stop) {
    const auto actual=fingerprint(file,stop);
    return actual.identity==expected.identity && actual.sha256==expected.sha256;
}
}
