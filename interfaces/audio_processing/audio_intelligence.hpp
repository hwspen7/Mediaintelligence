#pragma once
#include "audio_processing/audio_fingerprint.hpp"
#include "system_security/worker_containment.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include <bit>
namespace media {
inline constexpr std::size_t audio_wire_header=44,audio_wire_frame=3+audio_bands;
inline constexpr std::uint32_t audio_request_mode=3,audio_wire_version=14;
inline constexpr std::size_t audio_quality_bytes=8*(2+8*audio_channel_limit+audio_channel_limit*audio_channel_limit);
inline double audio_wire_double(std::span<const std::byte> payload,std::size_t at){
    const auto raw=wire_read(payload,at)|(static_cast<std::uint64_t>(wire_read(payload,at+4))<<32);
    const auto value=std::bit_cast<double>(raw);
    if(!std::isfinite(value))throw std::invalid_argument("Nonfinite audio metric");
    return value;
}
inline void audio_put_double(std::span<std::byte> payload,std::size_t at,double value){
    if(!std::isfinite(value))throw std::invalid_argument("Nonfinite audio metric");
    const auto raw=std::bit_cast<std::uint64_t>(value);
    wire_write(payload,at,static_cast<std::uint32_t>(raw));
    wire_write(payload,at+4,static_cast<std::uint32_t>(raw>>32));
}
inline AudioObservation parse_audio_samples(std::span<const std::byte> payload){
    if(payload.size()<audio_wire_header)throw std::invalid_argument("Truncated audio response");
    const auto count=wire_read(payload,0),rate=wire_read(payload,4),channels=wire_read(payload,8);
    const auto input=wire_read(payload,12)|(static_cast<std::uint64_t>(wire_read(payload,16))<<32);
    if(!count||count>audio_frame_limit||rate<audio_rate||rate>192000||!channels||channels>8||
        input>static_cast<std::uint64_t>(rate)*7200||payload.size()!=audio_wire_header+count*audio_wire_frame+audio_quality_bytes)
        throw std::invalid_argument("Invalid audio response extent");
    const auto resampled=input*audio_rate/rate;
    if(resampled<audio_window||count!=1+(resampled-audio_window)/audio_hop)
        throw std::invalid_argument("Audio response duration mismatch");
    const auto clipped=wire_read(payload,20)|(static_cast<std::uint64_t>(wire_read(payload,24))<<32);
    const auto rms=audio_wire_double(payload,28),peak=audio_wire_double(payload,36);
    if(clipped>input*channels||rms<0||peak<0||rms>1.+1e-12||peak>1.||rms>peak+1e-12)
        throw std::invalid_argument("Invalid audio amplitude evidence");
    AudioObservation result{{},rate,channels,input,{},clipped,input*channels,rms,peak};
    result.frames.reserve(count);
    for(unsigned i=0;i<count;++i){
        const auto data=payload.subspan(audio_wire_header+i*audio_wire_frame,audio_wire_frame);
        const auto flag=std::to_integer<unsigned>(data[0]);
        if(flag>1)throw std::invalid_argument("Invalid audio frame flag");
        AudioFrame frame;frame.informative=flag==1;
        frame.peak=static_cast<std::uint16_t>(std::to_integer<unsigned>(data[1])|(std::to_integer<unsigned>(data[2])<<8));
        if((frame.informative&&(!frame.peak||frame.peak>=audio_window/2))||(!frame.informative&&frame.peak))
            throw std::invalid_argument("Invalid spectral peak");
        unsigned energy{};
        for(unsigned j=0;j<audio_bands;++j){
            frame.bands[j]=std::to_integer<std::uint8_t>(data[j+3]);
            energy+=static_cast<unsigned>(frame.bands[j])*frame.bands[j];
        }
        if((!frame.informative&&energy)||(frame.informative&&(energy<62000||energy>68000)))
            throw std::invalid_argument("Invalid audio spectral normalization");
        result.frames.push_back(frame);
    }
    const auto offset=audio_wire_header+count*audio_wire_frame;
    const auto quality=payload.subspan(offset,audio_quality_bytes);
    const auto get=[&](std::size_t index,double maximum,bool signed_value=false){
        const auto value=audio_wire_double(quality,8*index);
        if(value<(signed_value?-1.:0.)||value>maximum)throw std::invalid_argument("Invalid audio channel metric");
        return value;
    };
    auto& cq=result.channel_quality;cq.frames=input;cq.channels=channels;
    cq.downmix_rms=get(0,1);cq.cancellation_ratio=get(1,1);
    double square{};
    for(unsigned j=0;j<audio_channel_limit;++j){
        const auto k=2+8*j;
        auto& c=cq.channel[j];c={get(k,1),get(k+1,1),get(k+2,1,true),get(k+3,2),get(k+4,1),get(k+5,1),get(k+6,1),get(k+7,1)};
        if(c.rms>c.peak+1e-12||std::abs(c.dc)>c.rms+1e-12||c.block_rms_min>c.block_rms_max||
           c.block_rms_max>c.peak+1e-12)throw std::invalid_argument("Invalid channel evidence ordering");
        if(j>=channels&&(c.rms||c.peak||c.dc||c.difference_rms||c.quiet_fraction||c.clipped_fraction||c.block_rms_min||c.block_rms_max))
            throw std::invalid_argument("Unexpected unused channel evidence");
        if(j<channels)square+=c.rms*c.rms/channels;
    }
    for(unsigned j=0;j<audio_channel_limit;++j)for(unsigned k=0;k<audio_channel_limit;++k){
        const auto index=j*audio_channel_limit+k;
        cq.correlation[index]=get(2+8*audio_channel_limit+index,1,true);
        if((j>=channels||k>=channels)&&cq.correlation[index]!=0)throw std::invalid_argument("Unexpected channel correlation");
    }
    for(unsigned j=0;j<channels;++j)for(unsigned k=0;k<channels;++k)
        if(cq.correlation[j*audio_channel_limit+k]!=cq.correlation[k*audio_channel_limit+j])
            throw std::invalid_argument("Asymmetric channel correlation");
    if(std::abs(std::sqrt(square)-result.rms)>2e-12||cq.downmix_rms>result.rms+2e-12)
        throw std::invalid_argument("Inconsistent audio channel energy");
    return result;
}
[[nodiscard]] AudioObservation observe_audio(const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const std::filesystem::path& workspace,
    const std::filesystem::path& source,WorkerLimits limits={256*1024*1024,120000},
    std::stop_token stop={},unsigned selected_channel=0);
}
