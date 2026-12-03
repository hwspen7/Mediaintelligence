#include "professional_media/native_flac.hpp"
#include <FLAC/stream_encoder.h>
#include <iostream>
#include <cstring>

namespace {
using Bytes=std::vector<std::byte>;
struct Output{Bytes data;std::size_t cursor{};};
FLAC__StreamEncoderWriteStatus write_cb(const FLAC__StreamEncoder*,const FLAC__byte* bytes,
    std::size_t n,unsigned,unsigned,void* user){
    auto& o=*static_cast<Output*>(user);
    try{
        if(n>4u*1024u*1024u-o.cursor)return FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR;
        if(o.data.size()<o.cursor+n)o.data.resize(o.cursor+n);
        std::memcpy(o.data.data()+o.cursor,bytes,n);o.cursor+=n;
        return FLAC__STREAM_ENCODER_WRITE_STATUS_OK;
    }catch(...){return FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR;}
}
FLAC__StreamEncoderSeekStatus seek_cb(const FLAC__StreamEncoder*,FLAC__uint64 at,void* user){
    auto& o=*static_cast<Output*>(user);
    if(at>o.data.size())return FLAC__STREAM_ENCODER_SEEK_STATUS_ERROR;
    o.cursor=static_cast<std::size_t>(at);return FLAC__STREAM_ENCODER_SEEK_STATUS_OK;
}
FLAC__StreamEncoderTellStatus tell_cb(const FLAC__StreamEncoder*,FLAC__uint64* at,void* user){
    *at=static_cast<Output*>(user)->cursor;return FLAC__STREAM_ENCODER_TELL_STATUS_OK;
}
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
Bytes fixture(unsigned bits){
    Output out;
    std::unique_ptr<FLAC__StreamEncoder,decltype(&FLAC__stream_encoder_delete)> encoder(
        FLAC__stream_encoder_new(),&FLAC__stream_encoder_delete);
    auto* e=encoder.get();
    require(e&&FLAC__stream_encoder_set_channels(e,2)&&FLAC__stream_encoder_set_bits_per_sample(e,bits)&&
        FLAC__stream_encoder_set_sample_rate(e,8000)&&FLAC__stream_encoder_set_total_samples_estimate(e,8192)&&
        FLAC__stream_encoder_set_verify(e,true),"FLAC encoder configuration");
    require(FLAC__stream_encoder_init_stream(e,write_cb,seek_cb,tell_cb,nullptr,&out)==
        FLAC__STREAM_ENCODER_INIT_STATUS_OK,"FLAC encoder initialization");
    std::vector<FLAC__int32> pcm(8192*2);
    for(std::size_t i=0;i<8192;++i){pcm[i*2]=1;pcm[i*2+1]=-3;}
    require(FLAC__stream_encoder_process_interleaved(e,pcm.data(),8192)&&FLAC__stream_encoder_finish(e),
        "FLAC fixture generation");
    return std::move(out.data);
}
media::native_flac::Decoded decode(const Bytes& b,unsigned channel=0){
    return media::native_flac::decode(b.size(),[&](std::uint64_t at,std::span<std::byte> out){
        if(at>b.size()||out.size()>b.size()-at)throw std::runtime_error("Fixture read bounds");
        std::copy_n(b.begin()+static_cast<std::ptrdiff_t>(at),out.size(),out.begin());
    },channel);
}
}
int main(){
    try{
        for(unsigned bits:{16u,24u,32u}){
            auto b=fixture(bits);
            const auto scale=std::ldexp(1.,static_cast<int>(bits)-1);
            const auto result=decode(b);
            const auto& o=result.observation;
            require(result.bits_per_sample==bits&&result.md5_present&&o.input_frames==8192&&o.channels==2,
                "Native FLAC depth and length");
            require(o.channel_quality.channel[0].dc==1./scale&&o.channel_quality.channel[1].dc==-3./scale&&
                o.peak_amplitude==3./scale&&std::abs(o.rms-std::sqrt(5.)/scale)<1e-15/scale,
                "Native FLAC samples lost precision");
            const auto selected=decode(b,2);
            require(selected.observation.channels==1&&selected.observation.rms==3./scale,
                "Native FLAC channel selection");
            b.pop_back();
            bool rejected=false;try{static_cast<void>(decode(b));}catch(const std::runtime_error&){rejected=true;}
            require(rejected,"Truncated FLAC accepted");
        }
        std::cout<<"FLAC 16/24/32-bit native precision, integrity and channel selection passed\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
