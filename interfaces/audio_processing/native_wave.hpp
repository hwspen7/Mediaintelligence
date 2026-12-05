#pragma once
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>
#include <algorithm>
#include <string_view>
#include "audio_processing/audio_channel_quality.hpp"

namespace media::wave {
enum class Encoding { signed_pcm, unsigned_pcm8, ieee_float };
struct Format {
    Encoding encoding{};
    unsigned channels{}, rate{}, container_bits{}, valid_bits{};
    std::uint64_t data_offset{}, data_bytes{}, frames{};
};
inline std::uint64_t le(std::span<const std::byte> data,std::size_t offset,unsigned bytes){
    if(!bytes||bytes>8||offset>data.size()||bytes>data.size()-offset)
        throw std::runtime_error("Truncated WAVE field");
    std::uint64_t result=0;
    for(unsigned i=0;i<bytes;++i)
        result|=std::to_integer<std::uint64_t>(data[offset+i])<<(8*i);
    return result;
}
inline bool tag(std::span<const std::byte> b,std::size_t at,std::string_view s){
    return at<=b.size()&&s.size()<=b.size()-at&&
        std::string_view(reinterpret_cast<const char*>(b.data()+at),s.size())==s;
}
// Read must fill the exact span at the specified source offset or throw.
// No file-sized allocation and no OS/codec dependency.
template<class Read>
Format parse(std::uint64_t length,Read&& read){
    if(length<44||length>16ull*1024*1024*1024)throw std::runtime_error("Invalid WAVE source length");
    std::array<std::byte,12> head{};read(0,head);
    const bool rf64=tag(head,0,"RF64");
    if((!rf64&&!tag(head,0,"RIFF"))||!tag(head,8,"WAVE"))
        throw std::runtime_error("Not a supported WAVE container");
    if(!rf64&&le(head,4,4)+8!=length)throw std::runtime_error("WAVE RIFF size mismatch");
    if(rf64&&le(head,4,4)!=0xffffffffu)throw std::runtime_error("Invalid RF64 extent marker");
    Format f;
    bool fmt=false, data=false, ds64=false;
    std::uint64_t rf_data=0,rf_samples=0,pos=12;
    unsigned chunks=0;
    while(pos<length){
        if(++chunks>65536||length-pos<8)throw std::runtime_error("WAVE chunk count or header invalid");
        std::array<std::byte,8> chunk{};read(pos,chunk);
        const auto start=pos+8;
        auto extent=le(chunk,4,4);
        if(rf64&&!ds64&&!tag(chunk,0,"ds64"))
            throw std::runtime_error("RF64 ds64 must precede all chunks");
        if(extent==0xffffffffu){
            if(!rf64||!ds64||!tag(chunk,0,"data"))
                throw std::runtime_error("Unsupported RF64 extended chunk size");
            extent=rf_data;
        }
        if(extent>length-start||extent%2>length-start-extent)
            throw std::runtime_error("WAVE chunk outside source");
        if(tag(chunk,0,"ds64")){
            if(!rf64||ds64||extent!=28)throw std::runtime_error("Unsupported RF64 ds64 table");
            std::array<std::byte,28> raw{};read(start,raw);
            if(le(raw,0,8)!=length-8||le(raw,24,4)!=0)
                throw std::runtime_error("Invalid RF64 size table");
            rf_data=le(raw,8,8);rf_samples=le(raw,16,8);ds64=true;
        }else if(tag(chunk,0,"fmt ")){
            if(fmt||extent<16||extent>4096)throw std::runtime_error("Invalid WAVE format chunk");
            std::vector<std::byte> raw(static_cast<std::size_t>(extent));read(start,raw);
            auto type=le(raw,0,2);
            f.channels=static_cast<unsigned>(le(raw,2,2));f.rate=static_cast<unsigned>(le(raw,4,4));
            f.container_bits=static_cast<unsigned>(le(raw,14,2));f.valid_bits=f.container_bits;
            if(type==0xfffe){
                constexpr std::array<unsigned,12> guid_tail{0,0,16,0,128,0,0,170,0,56,155,113};
                if(extent<40||le(raw,16,2)<22||le(raw,16,2)>extent-18)
                    throw std::runtime_error("Invalid WAVE extensible format");
                for(std::size_t i=0;i<guid_tail.size();++i)
                    if(std::to_integer<unsigned>(raw[28+i])!=guid_tail[i])
                        throw std::runtime_error("Unsupported WAVE subtype GUID");
                type=le(raw,24,4);
                f.valid_bits=static_cast<unsigned>(le(raw,18,2));
                const auto mask=static_cast<std::uint32_t>(le(raw,20,4));
                if(mask&&static_cast<unsigned>(std::popcount(mask))!=f.channels)
                    throw std::runtime_error("WAVE channel mask mismatch");
            }else if(extent!=16&&(extent<18||le(raw,16,2)>extent-18))
                throw std::runtime_error("Invalid WAVE extension size");
            if(!f.channels||f.channels>8||f.rate<8000||f.rate>192000||!f.valid_bits||
                f.valid_bits>f.container_bits)
                throw std::runtime_error("WAVE geometry exceeds policy");
            if(type==1&&(f.container_bits==8||f.container_bits==16||f.container_bits==24||f.container_bits==32)){
                f.encoding=f.container_bits==8?Encoding::unsigned_pcm8:Encoding::signed_pcm;
                if(f.container_bits==8&&f.valid_bits!=8)throw std::runtime_error("Unsupported packed PCM8");
            }else if(type==3&&(f.container_bits==32||f.container_bits==64)&&f.valid_bits==f.container_bits)
                f.encoding=Encoding::ieee_float;
            else throw std::runtime_error("Unsupported WAVE sample type");
            const auto stride=f.channels*(f.container_bits/8);
            if(le(raw,12,2)!=stride||le(raw,8,4)!=static_cast<std::uint64_t>(stride)*f.rate)
                throw std::runtime_error("WAVE alignment or byte rate mismatch");
            fmt=true;
        }else if(tag(chunk,0,"data")){
            if(!fmt||data||!extent||(rf64&&extent!=rf_data))
                throw std::runtime_error("Invalid WAVE data chunk");
            f.data_offset=start;f.data_bytes=extent;data=true;
        }
        pos=start+extent+extent%2;
    }
    if(!fmt||!data||(rf64&&!ds64))throw std::runtime_error("Incomplete WAVE container");
    const auto stride=f.channels*(f.container_bits/8);
    if(f.data_bytes%stride)throw std::runtime_error("Partial WAVE sample frame");
    f.frames=f.data_bytes/stride;
    if(!f.frames||f.frames>static_cast<std::uint64_t>(f.rate)*7200||
        (rf64&&rf_samples&&rf_samples!=f.frames))
        throw std::runtime_error("WAVE duration exceeds policy or disagrees with RF64");
    return f;
}
inline double sample(std::span<const std::byte> bytes,const Format& f){
    static_assert(sizeof(float)==4&&sizeof(double)==8&&
        std::numeric_limits<float>::is_iec559&&std::numeric_limits<double>::is_iec559);
    if(!f.valid_bits||f.valid_bits>f.container_bits||
        (f.encoding==Encoding::ieee_float&&((f.container_bits!=32&&f.container_bits!=64)||f.valid_bits!=f.container_bits))||
        (f.encoding==Encoding::unsigned_pcm8&&(f.container_bits!=8||f.valid_bits!=8))||
        (f.encoding==Encoding::signed_pcm&&(f.container_bits!=16&&f.container_bits!=24&&f.container_bits!=32))||
        (f.encoding!=Encoding::ieee_float&&f.encoding!=Encoding::unsigned_pcm8&&f.encoding!=Encoding::signed_pcm))
        throw std::runtime_error("Invalid WAVE sample representation");
    if(f.encoding==Encoding::ieee_float){
        const auto raw=le(bytes,0,f.container_bits/8);
        const double v=f.container_bits==32?
            static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(raw))):std::bit_cast<double>(raw);
        if(!std::isfinite(v)||std::abs(v)>audio_float_amplitude_limit)throw std::runtime_error("WAVE float outside bounded analysis domain");
        return v;
    }
    if(f.encoding==Encoding::unsigned_pcm8)
        return (static_cast<double>(le(bytes,0,1))-128.)/128.;
    const auto raw=le(bytes,0,f.container_bits/8);
    const auto padding=f.container_bits-f.valid_bits;
    if(padding&&(raw&((1ull<<padding)-1)))throw std::runtime_error("Nonzero WAVE padding bits");
    const auto bits=raw>>padding;
    const auto sign=1ull<<(f.valid_bits-1);
    const auto value=bits&sign?static_cast<std::int64_t>(bits)-static_cast<std::int64_t>(sign*2):
        static_cast<std::int64_t>(bits);
    return static_cast<double>(value)/static_cast<double>(sign);
}
template<class Read,class Sink>
void decode(const Format& f,Read&& read,Sink&& sink){
    if(!f.channels||f.channels>8||!f.container_bits||f.container_bits%8||f.container_bits>64||
        !f.valid_bits||f.valid_bits>f.container_bits||!f.frames||
        f.frames>std::numeric_limits<std::uint64_t>::max()/(f.channels*(f.container_bits/8))||
        f.data_bytes!=f.frames*f.channels*(f.container_bits/8)||
        f.data_offset>std::numeric_limits<std::uint64_t>::max()-f.data_bytes)
        throw std::runtime_error("Invalid WAVE decode format");
    const auto bytes=f.container_bits/8,stride=bytes*f.channels;
    std::vector<std::byte> block((256u*1024u/stride)*stride);
    std::array<double,8> values{};
    for(std::uint64_t offset=0;offset<f.data_bytes;){
        const auto n=static_cast<std::size_t>(std::min<std::uint64_t>(block.size(),f.data_bytes-offset));
        read(f.data_offset+offset,std::span(block).first(n));
        for(std::size_t i=0;i<n;i+=stride){
            for(unsigned c=0;c<f.channels;++c)
                values[c]=sample(std::span<const std::byte>(block).subspan(i+c*bytes,bytes),f);
            sink(values);
        }
        offset+=n;
    }
}
} // namespace media::wave
