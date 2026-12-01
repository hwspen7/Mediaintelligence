#pragma once
#include "media/file_reader.hpp"

namespace media {
// Primary-stream evidence only. The expected digest must come from a trusted
// source, not from the same untrusted directory as the model.
struct ArtifactExpectation {
    std::uint64_t bytes{};
    std::string sha256;
};
[[nodiscard]] Fingerprint verify_artifact(const std::filesystem::path& file,
    const ArtifactExpectation& expectation, std::stop_token stop = {});
[[nodiscard]] bool audit_unchanged(const std::filesystem::path& file,
    const Fingerprint& expected, std::stop_token stop = {});
}
