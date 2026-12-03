#pragma once
#include "storage_engine/file_reader.hpp"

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
struct FileAudit {
    Fingerprint content;
    FileMetadata metadata;
};
// Read-only stable observation. Named stream bytes and privileged security
// metadata are not covered by this audit.
[[nodiscard]] FileAudit audit_file(const std::filesystem::path& file,std::stop_token stop={});
[[nodiscard]] bool verify_file_audit(const std::filesystem::path& file,
    const FileAudit& expected,std::stop_token stop={});
}
