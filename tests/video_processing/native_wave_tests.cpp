#include "audio_processing/native_wave.hpp"
#include "audio_processing/audio_intelligence.hpp"
#include <iostream>

namespace {
using B=std::vector<std::byte>;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void put(B& b,std::uint64_t value,unsigned n){
    for(unsigned i=0;i<n;++i)b.push_back(static_cast<std::byte>((value>>(8*i))&255u));
}
void tag(B& b,std::string_view value){for(char c:value)b.push_back(static_cast<std::byte>(c));}
B fixture(unsigned bits,unsigned type,std::uint64_t value,bool rf64=false){
    B b;
    const auto bytes=bits/8;
    const auto extent=static_cast<std::uint64_t>(36+bytes+bytes%2+(rf64?36:0));
    tag(b,rf64?"RF64":"RIFF");put(b,rf64?0xffffffffu:extent,4);tag(b,"WAVE");
    if(rf64){tag(b,"ds64");put(b,28,4);put(b,extent,8);put(b,bytes,8);put(b,1,8);put(b,0,4);}
    tag(b,"fmt ");put(b,16,4);put(b,type,2);put(b,1,2);put(b,48000,4);
    put(b,48000*bytes,4);put(b,bytes,2);put(b,bits,2);
    tag(b,"data");put(b,rf64?0xffffffffu:bytes,4);put(b,value,bytes);
    if(bytes%2)put(b,0,1);
    return b;
}
double decode(const B& b){
    const auto read=[&](std::uint64_t offset,std::span<std::byte> out){
        if(offset>b.size()||out.size()>b.size()-offset)throw std::runtime_error("Fixture read outside source");
        std::copy_n(b.begin()+static_cast<std::ptrdiff_t>(offset),out.size(),out.begin());
    };
    const auto f=media::wave::parse(b.size(),read);
    unsigned count=0;double value=0;
    media::wave::decode(f,read,[&](const auto& v){++count;value=v[0];});
    require(count==1&&f.frames==1,"WAVE frame count mismatch");
    return value;
}
template<class F>void rejects(F&& f){
    bool rejected=false;try{f();}catch(const std::runtime_error&){rejected=true;}
    require(rejected,"Malformed WAVE accepted");
}
}
int main(){
    try{
        require(decode(fixture(8,1,129))==1./128.,"Unsigned PCM8");
        require(decode(fixture(16,1,65535))==-1./32768.,"Signed PCM16");
        require(decode(fixture(24,1,1))==std::ldexp(1.,-23),"PCM24 below PCM16 resolution");
        require(decode(fixture(32,1,0xffffffffu))==-std::ldexp(1.,-31),"PCM32 signed precision");
        const auto f32=std::ldexp(1.f,-30);
        const auto f64=std::ldexp(1.,-45);
        require(decode(fixture(32,3,std::bit_cast<std::uint32_t>(f32)))==static_cast<double>(f32),"Float32 precision");
        require(decode(fixture(64,3,std::bit_cast<std::uint64_t>(f64),true))==f64,"RF64 Float64 precision");
        rejects([]{static_cast<void>(decode(fixture(64,3,0x7ff8000000000000ull)));});
        auto truncated=fixture(24,1,1);truncated.pop_back();
        rejects([&]{static_cast<void>(decode(truncated));});
        media::AudioFingerprintBuilder builder(8000,1);
        std::array<double,media::audio_channel_limit> values{};
        values[0]=f64;
        for(unsigned i=0;i<media::audio_window;++i)builder.append_frame(values);
        const auto observation=builder.finish();
        require(observation.rms==f64&&observation.peak_amplitude==f64&&
            observation.channel_quality.channel[0].dc==f64,"Sub-PCM16 quality precision");
        std::array<std::byte,8> wire{};
        media::audio_put_double(wire,0,f64);
        require(media::audio_wire_double(wire,0)==f64,"Binary64 IPC preservation");
        require(decode(fixture(32,3,std::bit_cast<std::uint32_t>(1.25f)))==1.25,"Float32 overshoot preserved");
        rejects([]{static_cast<void>(decode(fixture(64,3,std::bit_cast<std::uint64_t>(17.))));});
        media::AudioFingerprintBuilder high(8000,1,media::audio_frame_limit,media::AudioSampleDomain::bounded_float64);
        values[0]=1.25;
        for(unsigned i=0;i<media::audio_window;++i)high.append_frame(values);
        const auto loud=high.finish();
        std::vector<std::byte> encoded(media::audio_wire_header+loud.frames.size()*media::audio_wire_frame+media::audio_quality_bytes);
        const auto n=media::write_audio_samples(encoded,loud);
        const auto decoded=media::parse_audio_samples(std::span(encoded).first(n));
        require(decoded.sample_domain==media::AudioSampleDomain::bounded_float64&&decoded.rms==1.25&&
            decoded.peak_amplitude==1.25&&decoded.clipped_samples==media::audio_window,"Float64 overshoot wire round trip");
        media::wire_write(encoded,44,0);
        bool wrong_domain=false;
        try{static_cast<void>(media::parse_audio_samples(encoded));}catch(const std::invalid_argument&){wrong_domain=true;}
        require(wrong_domain,"Overshoot cannot masquerade as unit domain");
        std::cout<<"Native WAVE and Float64 metric tests passed\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
