#pragma once
#include "storage_engine/file_reader.hpp"
#include "storage_engine/media_codec.hpp"
#include "system_security/worker_containment.hpp"
#include "execution_runtime/binary_protocol.hpp"
namespace media {
inline constexpr unsigned av_audit_mode=9,av_audit_version=1,av_audit_limit=32;
inline constexpr std::size_t av_audit_row_bytes=48,av_audit_response_limit=4+av_audit_limit*av_audit_row_bytes;
enum class AuditStreamType:std::uint32_t{unknown=0,video=1,audio=2,subtitle=3,data=4,attachment=5};
enum class AuditStreamStatus:std::uint32_t{packet_only=0,decoded=1,decode_failed=2,unsupported=3};
struct AuditStream{
    AuditStreamType type{};SourceCodec codec{};SourceTagPresence tags{};SourceTransfer transfer{};
    AuditStreamStatus status{};unsigned bit_depth{},packets{},frames{},width{},height{},rate{},channels{};
};
struct AvAudit{FileIdentity identity;std::vector<AuditStream> streams;};
inline std::vector<AuditStream> parse_av_audit(std::span<const std::byte> payload){
    const auto count=wire_read(payload,0);
    if(!count||count>av_audit_limit||payload.size()!=4+static_cast<std::size_t>(count)*av_audit_row_bytes)
        throw std::invalid_argument("Invalid AV audit response extent");
    std::vector<AuditStream> result;result.reserve(count);
    for(unsigned i=0;i<count;++i){
        const auto row=payload.subspan(4+static_cast<std::size_t>(i)*av_audit_row_bytes,av_audit_row_bytes);
        AuditStream s{static_cast<AuditStreamType>(wire_read(row,0)),static_cast<SourceCodec>(wire_read(row,4)),static_cast<SourceTagPresence>(wire_read(row,8)),
            static_cast<SourceTransfer>(wire_read(row,12)),static_cast<AuditStreamStatus>(wire_read(row,16)),wire_read(row,20),wire_read(row,24),wire_read(row,28),
            wire_read(row,32),wire_read(row,36),wire_read(row,40),wire_read(row,44)};
        if(static_cast<unsigned>(s.type)>5||static_cast<unsigned>(s.status)>3||!tag_presence_valid(s.tags)||!source_transfer_valid(s.transfer)||
            s.bit_depth>64||s.packets>1000000||s.frames>1000000||s.width>1000000||s.height>1000000||s.rate>768000||s.channels>64||
            (s.status==AuditStreamStatus::decoded&&(!s.frames||!s.packets))||
            (s.type==AuditStreamType::video&&!video_codec_id(s.codec))||(s.type==AuditStreamType::audio&&!audio_codec_id(s.codec)))
            throw std::invalid_argument("Invalid AV stream evidence");
        result.push_back(s);
    }
    return result;
}
[[nodiscard]] AvAudit observe_av_audit(const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const std::filesystem::path& workspace,const std::filesystem::path& source,WorkerLimits limits,std::stop_token stop={});
}
