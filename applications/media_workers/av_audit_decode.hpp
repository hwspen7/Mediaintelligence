#pragma once
#include "professional_media/av_audit.hpp"
#include "video_processing/video_intelligence.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "professional_media/av_decode.hpp"
#include "video_stream.hpp"
#endif
#include <limits>
#include <memory>
inline std::size_t decode_av_audit(std::span<const std::byte> request,std::span<std::byte> response){
#ifdef MEDIA_PROFESSIONAL_CODECS
    namespace av=media::professional_av;
    if(request.size()!=media::video_request_bytes||media::wire_read(request,24)!=media::av_audit_version||
        media::wire_read(request,32)!=media::av_audit_mode||media::wire_read(request,0)||media::wire_read(request,4)||media::wire_read(request,28))
        throw std::invalid_argument("Invalid AV audit request");
    const auto wide=[&](std::size_t at){return media::wire_read(request,at)|(static_cast<std::uint64_t>(media::wire_read(request,at+4))<<32);};
    const auto value=wide(8),length=wide(16);
    if(!value||value>std::numeric_limits<std::uintptr_t>::max()||length<12||length>16ull*1024*1024*1024)
        throw std::invalid_argument("AV audit source extent");
    const auto handle=reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
    LARGE_INTEGER extent{};
    if(GetFileType(handle)!=FILE_TYPE_DISK||!GetFileSizeEx(handle,&extent)||extent.QuadPart<0||static_cast<std::uint64_t>(extent.QuadPart)!=length)
        throw std::runtime_error("AV audit inherited handle");
    const auto source=std::make_shared<media_worker::FileSource>(handle,length);
    const auto read=[&](std::uint64_t at,std::span<std::byte> data){
        if(at>length||data.size()>length-at||data.size()>std::numeric_limits<DWORD>::max())throw std::runtime_error("AV audit read range");
        std::lock_guard lock(source->mutex);
        LARGE_INTEGER offset{};offset.QuadPart=static_cast<LONGLONG>(at);DWORD got{};
        if(!SetFilePointerEx(source->handle,offset,nullptr,FILE_BEGIN)||!ReadFile(source->handle,data.data(),static_cast<DWORD>(data.size()),&got,nullptr)||got!=data.size())
            throw std::runtime_error("AV audit source read");
    };
    av::Input input(length,read);
    const auto n=input.context()->nb_streams;
    if(!n||n>media::av_audit_limit||response.size()<4+static_cast<std::size_t>(n)*media::av_audit_row_bytes)
        throw std::runtime_error("AV audit response budget");
    const auto packets=input.audit_packets();
    media::wire_write(response,0,n);
    for(unsigned i=0;i<n;++i){
        const auto& p=input.parameters(static_cast<int>(i));
        const auto type=p.codec_type==AVMEDIA_TYPE_VIDEO?media::AuditStreamType::video:p.codec_type==AVMEDIA_TYPE_AUDIO?media::AuditStreamType::audio:
            p.codec_type==AVMEDIA_TYPE_SUBTITLE?media::AuditStreamType::subtitle:p.codec_type==AVMEDIA_TYPE_DATA?media::AuditStreamType::data:
            p.codec_type==AVMEDIA_TYPE_ATTACHMENT?media::AuditStreamType::attachment:media::AuditStreamType::unknown;
        auto status=media::AuditStreamStatus::packet_only;unsigned frames=0;
        const bool primary_media=type==media::AuditStreamType::video||type==media::AuditStreamType::audio;
        if(primary_media){
            const bool allowed=type==media::AuditStreamType::video?av::video_codec(p.codec_id):av::audio_codec(p.codec_id);
            if(!allowed)status=media::AuditStreamStatus::unsupported;
            else{
                try{
                    av::Input decoder(length,read);
                    if(decoder.context()->nb_streams!=n||decoder.parameters(static_cast<int>(i)).codec_id!=p.codec_id)throw std::runtime_error("AV audit stream changed");
                    if(decoder.decode(static_cast<int>(i),[&](const AVFrame& frame){
                        if(type==media::AuditStreamType::video&&(frame.width<=0||frame.height<=0))throw std::runtime_error("Invalid audit video geometry");
                        if(type==media::AuditStreamType::audio&&(frame.nb_samples<=0||frame.sample_rate<=0||frame.ch_layout.nb_channels<=0))throw std::runtime_error("Invalid audit audio geometry");
                        ++frames;return true;
                    })&&frames&&packets[i])status=media::AuditStreamStatus::decoded;
                    else status=media::AuditStreamStatus::decode_failed;
                }catch(const std::bad_alloc&){throw;}catch(const std::exception&){status=media::AuditStreamStatus::decode_failed;}
            }
        }
        auto row=response.subspan(4+static_cast<std::size_t>(i)*media::av_audit_row_bytes,media::av_audit_row_bytes);
        const unsigned bits=type==media::AuditStreamType::audio?av::source_depth(p):p.bits_per_raw_sample>0&&p.bits_per_raw_sample<=64?static_cast<unsigned>(p.bits_per_raw_sample):0u;
        const auto nonnegative=[](int value){return value>0?static_cast<unsigned>(value):0u;};
        const std::array<unsigned,12> fields{static_cast<unsigned>(type),static_cast<unsigned>(av::source_codec(p.codec_id)),
            static_cast<unsigned>(av::source_tags(input.context(),static_cast<int>(i))),static_cast<unsigned>(av::source_transfer(p.color_trc)),
            static_cast<unsigned>(status),bits,packets[i],frames,nonnegative(p.width),nonnegative(p.height),nonnegative(p.sample_rate),nonnegative(p.ch_layout.nb_channels)};
        for(std::size_t k=0;k<fields.size();++k)media::wire_write(row,k*4,fields[k]);
    }
    return 4+static_cast<std::size_t>(n)*media::av_audit_row_bytes;
#else
    static_cast<void>(request);static_cast<void>(response);throw std::runtime_error("Professional AV audit SDK not configured");
#endif
}
