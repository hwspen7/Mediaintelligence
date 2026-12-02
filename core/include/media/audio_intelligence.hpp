#pragma once
#include "media/audio_fingerprint.hpp"
#include "media/worker_containment.hpp"
#include "media/binary_protocol.hpp"
namespace media {
inline constexpr std::size_t audio_wire_header=36,audio_wire_frame=3+audio_bands;
inline constexpr std::uint32_t audio_request_mode=3;
inline AudioObservation parse_audio_samples(std::span<const std::byte> payload){
    if(payload.size()<audio_wire_header)throw std::invalid_argument("Truncated audio response");
    const auto count=wire_read(payload,0),rate=wire_read(payload,4),channels=wire_read(payload,8);
    const auto input=wire_read(payload,12)|(static_cast<std::uint64_t>(wire_read(payload,16))<<32);
    if(!count||count>audio_frame_limit||rate<audio_rate||rate>192000||!channels||channels>8||
        input>static_cast<std::uint64_t>(rate)*7200||payload.size()!=audio_wire_header+count*audio_wire_frame)
        throw std::invalid_argument("Invalid audio response extent");
    const auto resampled=input*audio_rate/rate;
    if(resampled<audio_window||count!=1+(resampled-audio_window)/audio_hop)
        throw std::invalid_argument("Audio response duration mismatch");
    const auto clipped=wire_read(payload,20)|(static_cast<std::uint64_t>(wire_read(payload,24))<<32);
    const auto rms=wire_read(payload,28),peak=wire_read(payload,32);
    if(clipped>input*channels||rms>1000000||peak>1000000||rms>peak)
        throw std::invalid_argument("Invalid audio amplitude evidence");
    AudioObservation result{{},rate,channels,input,{},clipped,input*channels,rms/1000000.,peak/1000000.};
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
    return result;
}
[[nodiscard]] AudioObservation observe_audio(const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const std::filesystem::path& workspace,
    const std::filesystem::path& source,WorkerLimits limits={256*1024*1024,120000},
    std::stop_token stop={});
}
