#include "system_security/integrity.hpp"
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
FileAudit audit_file(const std::filesystem::path& file,std::stop_token stop){
    if(stop.stop_requested())throw Cancelled{};
    FileReader reader(file);
    const auto initial=reader.identity();
    auto metadata=reader.metadata();
    auto content=fingerprint(file,stop);
    if(content.identity!=initial||reader.identity()!=initial||reader.metadata()!=metadata)
        throw std::runtime_error("File metadata changed during audit");
    if(stop.stop_requested())throw Cancelled{};
    return {std::move(content),std::move(metadata)};
}
bool verify_file_audit(const std::filesystem::path& file,const FileAudit& expected,std::stop_token stop){
    const auto current=audit_file(file,stop);
    return current.content.identity==expected.content.identity&&
        current.content.sha256==expected.content.sha256&&current.metadata==expected.metadata;
}

}
