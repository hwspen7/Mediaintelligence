#pragma once
#include "audio_processing/audio_fingerprint.hpp"
#include <FLAC/stream_decoder.h>
#include <functional>
#include <memory>
#include <limits>

namespace media::native_flac {
using Reader=std::function<void(std::uint64_t,std::span<std::byte>)>;
struct Decoded {
    AudioObservation observation;
    unsigned bits_per_sample{};
    bool md5_present{};
};
struct State {
    const Reader& read;
    std::uint64_t length{},position{},frames{},declared{};
    unsigned selection{},rate{},channels{},bits{};
    std::size_t limit{};
    bool failed{},metadata{},md5_present{};
    std::unique_ptr<AudioFingerprintBuilder> builder;
    State(const Reader& r,std::uint64_t n,unsigned s,std::size_t l):read(r),length(n),selection(s),limit(l){}
    static FLAC__StreamDecoderReadStatus read_cb(const FLAC__StreamDecoder*,FLAC__byte* buffer,
        std::size_t* bytes,void* user){
        auto& s=*static_cast<State*>(user);
        if(!bytes||!buffer||!*bytes||s.failed)return FLAC__STREAM_DECODER_READ_STATUS_ABORT;
        try{
            const auto n=static_cast<std::size_t>(std::min<std::uint64_t>(
                std::min<std::size_t>(*bytes,256u*1024u),s.length-s.position));
            if(!n){*bytes=0;return FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;}
            s.read(s.position,{reinterpret_cast<std::byte*>(buffer),n});
            s.position+=n;*bytes=n;
            return FLAC__STREAM_DECODER_READ_STATUS_CONTINUE;
        }catch(...){s.failed=true;*bytes=0;return FLAC__STREAM_DECODER_READ_STATUS_ABORT;}
    }
    static FLAC__StreamDecoderSeekStatus seek_cb(const FLAC__StreamDecoder*,FLAC__uint64 offset,void* user){
        auto& s=*static_cast<State*>(user);
        if(offset>s.length||s.failed)return FLAC__STREAM_DECODER_SEEK_STATUS_ERROR;
        s.position=offset;return FLAC__STREAM_DECODER_SEEK_STATUS_OK;
    }
    static FLAC__StreamDecoderTellStatus tell_cb(const FLAC__StreamDecoder*,FLAC__uint64* offset,void* user){
        *offset=static_cast<State*>(user)->position;return FLAC__STREAM_DECODER_TELL_STATUS_OK;
    }
    static FLAC__StreamDecoderLengthStatus length_cb(const FLAC__StreamDecoder*,FLAC__uint64* size,void* user){
        *size=static_cast<State*>(user)->length;return FLAC__STREAM_DECODER_LENGTH_STATUS_OK;
    }
    static FLAC__bool eof_cb(const FLAC__StreamDecoder*,void* user){
        const auto& s=*static_cast<State*>(user);return s.position==s.length;
    }
    static void error_cb(const FLAC__StreamDecoder*,FLAC__StreamDecoderErrorStatus,void* user){
        static_cast<State*>(user)->failed=true;
    }
    static void metadata_cb(const FLAC__StreamDecoder*,const FLAC__StreamMetadata* value,void* user){
        auto& s=*static_cast<State*>(user);
        if(s.failed)return;
        if(value->type!=FLAC__METADATA_TYPE_STREAMINFO)return;
        try{
            if(s.metadata)throw std::runtime_error("Duplicate FLAC STREAMINFO");
            const auto& info=value->data.stream_info;
            s.rate=info.sample_rate;s.channels=info.channels;s.bits=info.bits_per_sample;s.declared=info.total_samples;
            if(s.bits<4||s.bits>32||s.rate<8000||s.rate>192000||!s.channels||s.channels>8||
                s.selection>s.channels||s.declared>static_cast<std::uint64_t>(s.rate)*7200||
                !info.min_blocksize||info.max_blocksize<info.min_blocksize)
                throw std::runtime_error("Unsupported FLAC stream geometry");
            s.md5_present=std::any_of(std::begin(info.md5sum),std::end(info.md5sum),[](auto b){return b!=0;});
            s.builder=std::make_unique<AudioFingerprintBuilder>(s.rate,s.selection?1u:s.channels,s.limit);
            s.metadata=true;
        }catch(...){s.failed=true;}
    }
    static FLAC__StreamDecoderWriteStatus write_cb(const FLAC__StreamDecoder*,const FLAC__Frame* frame,
        const FLAC__int32* const* buffer,void* user){
        auto& s=*static_cast<State*>(user);
        try{
            if(s.failed||!s.metadata||!s.builder||!frame||!buffer||
                frame->header.channels!=s.channels||frame->header.sample_rate!=s.rate||
                frame->header.bits_per_sample!=s.bits||!frame->header.blocksize||
                frame->header.blocksize>65535)
                throw std::runtime_error("Invalid FLAC frame geometry");
            const auto n=frame->header.blocksize;
            if(s.frames>static_cast<std::uint64_t>(s.rate)*7200-n||
                (s.declared&&(s.frames>s.declared||n>s.declared-s.frames)))
                throw std::runtime_error("FLAC frame count exceeds declared extent");
            const auto scale=std::ldexp(1.,static_cast<int>(s.bits)-1);
            for(unsigned c=0;c<s.channels;++c)if(!buffer[c])throw std::runtime_error("Missing FLAC channel");
            for(unsigned i=0;i<n;++i){
                std::array<double,audio_channel_limit> values{};
                for(unsigned c=0;c<s.channels;++c){
                    const double sample=static_cast<double>(buffer[c][i]);
                    if(sample< -scale||sample>=scale)throw std::runtime_error("FLAC sample outside native depth");
                    if(!s.selection)values[c]=sample/scale;
                    else if(c==s.selection-1)values[0]=sample/scale;
                }
                s.builder->append_frame(values);
            }
            s.frames+=n;return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
        }catch(...){s.failed=true;return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;}
    }
};
inline Decoded decode(std::uint64_t length,const Reader& read,unsigned selection=0,
    std::size_t limit=audio_frame_limit){
    if(!read||length<42||length>16ull*1024*1024*1024||selection>8||!limit||limit>audio_frame_limit)
        throw std::invalid_argument("FLAC source or budget invalid");
    std::array<std::byte,4> magic{};
    read(0,magic);
    if(magic!=std::array{std::byte{'f'},std::byte{'L'},std::byte{'a'},std::byte{'C'}})
        throw std::runtime_error("Native FLAC marker required");
    State state(read,length,selection,limit);
    std::unique_ptr<FLAC__StreamDecoder,decltype(&FLAC__stream_decoder_delete)> decoder(
        FLAC__stream_decoder_new(),&FLAC__stream_decoder_delete);
    if(!decoder||!FLAC__stream_decoder_set_md5_checking(decoder.get(),true))
        throw std::runtime_error("Initialize FLAC digest checking");
    if(FLAC__stream_decoder_init_stream(decoder.get(),&State::read_cb,&State::seek_cb,
        &State::tell_cb,&State::length_cb,&State::eof_cb,&State::write_cb,&State::metadata_cb,
        &State::error_cb,&state)!=FLAC__STREAM_DECODER_INIT_STATUS_OK)
        throw std::runtime_error("Initialize FLAC native decoder");
    const bool decoded=FLAC__stream_decoder_process_until_end_of_stream(decoder.get())!=0;
    const auto end=FLAC__stream_decoder_get_state(decoder.get());
    const bool integrity=FLAC__stream_decoder_finish(decoder.get())!=0;
    if(!decoded||end!=FLAC__STREAM_DECODER_END_OF_STREAM||!integrity||state.failed||
        !state.metadata||!state.builder||state.position!=length||!state.frames||
        (state.declared&&state.frames!=state.declared))
        throw std::runtime_error("FLAC incomplete decode or stream integrity error");
    auto observation=state.builder->finish();
    if(observation.input_frames!=state.frames)throw std::runtime_error("FLAC native frame accounting mismatch");
    return {std::move(observation),state.bits,state.md5_present};
}
}
