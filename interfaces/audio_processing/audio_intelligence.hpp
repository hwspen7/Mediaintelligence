#pragma once
#include "audio_processing/audio_fingerprint.hpp"
#include "system_security/worker_containment.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include <bit>
namespace media {
inline constexpr std::size_t audio_wire_header=60,audio_wire_frame=3+audio_bands;
inline constexpr std::uint32_t audio_request_mode=3,audio_wire_version=16;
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
inline std::size_t write_audio_samples(std::span<std::byte> response,const AudioObservation& observation){
    const auto count=observation.frames.size();
    if(!count||count>audio_frame_limit||response.size()<audio_wire_header+count*audio_wire_frame+audio_quality_bytes)
        throw std::invalid_argument("Invalid audio response budget");
    wire_write(response,0,static_cast<std::uint32_t>(count));
    wire_write(response,4,observation.source_rate);wire_write(response,8,observation.channels);
    wire_write(response,12,static_cast<std::uint32_t>(observation.input_frames));
    wire_write(response,16,static_cast<std::uint32_t>(observation.input_frames>>32));
    wire_write(response,20,static_cast<std::uint32_t>(observation.clipped_samples));
    wire_write(response,24,static_cast<std::uint32_t>(observation.clipped_samples>>32));
    audio_put_double(response,28,observation.rms);audio_put_double(response,36,observation.peak_amplitude);
    wire_write(response,44,static_cast<std::uint32_t>(observation.sample_domain));
    if(!audio_codec_id(observation.source_codec)||observation.source_bit_depth>64||!tag_presence_valid(observation.source_tags))
        throw std::invalid_argument("Invalid source audio metadata");
    wire_write(response,48,static_cast<std::uint32_t>(observation.source_codec));
    wire_write(response,52,observation.source_bit_depth);
    wire_write(response,56,static_cast<std::uint32_t>(observation.source_tags));
    for(std::size_t i=0;i<count;++i){
        const auto& frame=observation.frames[i];
        auto out=response.subspan(audio_wire_header+i*audio_wire_frame,audio_wire_frame);
        out[0]=static_cast<std::byte>(frame.informative?1:0);
        out[1]=static_cast<std::byte>(frame.peak&255u);out[2]=static_cast<std::byte>(frame.peak>>8);
        for(unsigned j=0;j<audio_bands;++j)out[j+3]=static_cast<std::byte>(frame.bands[j]);
    }
    const auto offset=audio_wire_header+count*audio_wire_frame;
    auto quality=response.subspan(offset,audio_quality_bytes);
    const auto put=[&](std::size_t index,double value){audio_put_double(quality,index*8,value);};
    const auto& cq=observation.channel_quality;
    put(0,cq.downmix_rms);put(1,cq.cancellation_ratio);
    for(unsigned j=0;j<audio_channel_limit;++j){
        const auto& c=cq.channel[j];const auto k=2+8*j;
        put(k,c.rms);put(k+1,c.peak);put(k+2,c.dc);put(k+3,c.difference_rms);
        put(k+4,c.quiet_fraction);put(k+5,c.clipped_fraction);put(k+6,c.block_rms_min);put(k+7,c.block_rms_max);
    }
    for(std::size_t j=0;j<cq.correlation.size();++j)put(2+8*audio_channel_limit+j,cq.correlation[j]);
    return offset+audio_quality_bytes;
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
    const auto raw_domain=wire_read(payload,44);
    if(raw_domain>1)throw std::invalid_argument("Unknown audio sample domain");
    const auto domain=static_cast<AudioSampleDomain>(raw_domain);
    const double amplitude=domain==AudioSampleDomain::bounded_float64?audio_float_amplitude_limit:1.;
    const double tolerance=amplitude*1e-8;
    const auto rms=audio_wire_double(payload,28),peak=audio_wire_double(payload,36);
    if(clipped>input*channels||rms<0||peak<0||rms>amplitude+tolerance||peak>amplitude||rms>peak+tolerance)
        throw std::invalid_argument("Invalid audio amplitude evidence");
    AudioObservation result{{},rate,channels,input,{},clipped,input*channels,rms,peak,{},domain};
    result.source_codec=static_cast<SourceCodec>(wire_read(payload,48));
    result.source_bit_depth=wire_read(payload,52);
    result.source_tags=static_cast<SourceTagPresence>(wire_read(payload,56));
    if(!audio_codec_id(result.source_codec)||result.source_bit_depth>64||!tag_presence_valid(result.source_tags))
        throw std::invalid_argument("Invalid source audio metadata");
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
    const auto get=[&](std::size_t index,double maximum,double minimum=0.){
        const auto value=audio_wire_double(quality,8*index);
        if(value<minimum||value>maximum)throw std::invalid_argument("Invalid audio channel metric");
        return value;
    };
    auto& cq=result.channel_quality;cq.frames=input;cq.channels=channels;
    cq.downmix_rms=get(0,amplitude+tolerance);cq.cancellation_ratio=get(1,1);
    double square{};
    for(unsigned j=0;j<audio_channel_limit;++j){
        const auto k=2+8*j;
        auto& c=cq.channel[j];c={get(k,amplitude+tolerance),get(k+1,amplitude),get(k+2,amplitude+tolerance,-amplitude-tolerance),get(k+3,2*amplitude+tolerance),get(k+4,1),get(k+5,1),get(k+6,amplitude+tolerance),get(k+7,amplitude+tolerance)};
        if(c.rms>c.peak+tolerance||std::abs(c.dc)>c.rms+tolerance||c.block_rms_min>c.block_rms_max||
           c.block_rms_max>c.peak+tolerance)throw std::invalid_argument("Invalid channel evidence ordering");
        if(j>=channels&&(c.rms||c.peak||c.dc||c.difference_rms||c.quiet_fraction||c.clipped_fraction||c.block_rms_min||c.block_rms_max))
            throw std::invalid_argument("Unexpected unused channel evidence");
        if(j<channels)square+=c.rms*c.rms/channels;
    }
    for(unsigned j=0;j<audio_channel_limit;++j)for(unsigned k=0;k<audio_channel_limit;++k){
        const auto index=j*audio_channel_limit+k;
        cq.correlation[index]=get(2+8*audio_channel_limit+index,1,-1.);
        if((j>=channels||k>=channels)&&cq.correlation[index]!=0)throw std::invalid_argument("Unexpected channel correlation");
    }
    for(unsigned j=0;j<channels;++j)for(unsigned k=0;k<channels;++k)
        if(cq.correlation[j*audio_channel_limit+k]!=cq.correlation[k*audio_channel_limit+j])
            throw std::invalid_argument("Asymmetric channel correlation");
    if(std::abs(std::sqrt(square)-result.rms)>tolerance||cq.downmix_rms>result.rms+tolerance)
        throw std::invalid_argument("Inconsistent audio channel energy");
    return result;
}
[[nodiscard]] AudioObservation observe_audio(const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const std::filesystem::path& workspace,
    const std::filesystem::path& source,WorkerLimits limits={256*1024*1024,120000},
    std::stop_token stop={},unsigned selected_channel=0);
}
