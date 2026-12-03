#include "extended_audio.hpp"
#include "extended_input.hpp"
#include <wrl/client.h>
extern "C" {
#include <libswresample/swresample.h>
#include <libavutil/channel_layout.h>
}
#include <array>
#include <memory>
namespace media_worker {
namespace {
struct Stream {
    Microsoft::WRL::ComPtr<IStream> value;
    std::uint64_t length{};
    static int read(void* opaque,std::uint8_t* out,int requested){
        if(requested<=0)return AVERROR(EINVAL);
        auto& self=*static_cast<Stream*>(opaque);
        ULONG actual{};
        if(FAILED(self.value->Read(out,static_cast<ULONG>(requested),&actual)))return AVERROR(EIO);
        if(actual>static_cast<ULONG>(requested))return AVERROR(EIO);
        return actual?static_cast<int>(actual):AVERROR_EOF;
    }
    static std::int64_t seek(void* opaque,std::int64_t offset,int mode){
        auto& self=*static_cast<Stream*>(opaque);
        if(mode&AVSEEK_SIZE)return static_cast<std::int64_t>(self.length);
        mode&=~AVSEEK_FORCE;
        if(mode!=SEEK_SET&&mode!=SEEK_CUR&&mode!=SEEK_END)return AVERROR(EINVAL);
        LARGE_INTEGER movement{};movement.QuadPart=offset;ULARGE_INTEGER position{};
        if(FAILED(self.value->Seek(movement,static_cast<DWORD>(mode),&position)))return AVERROR(EINVAL);
        return static_cast<std::int64_t>(position.QuadPart);
    }
};
struct Resampler{SwrContext* value{};~Resampler(){swr_free(&value);}};
struct Layout{AVChannelLayout value{};~Layout(){av_channel_layout_uninit(&value);}};
}
media::AudioObservation decode_extended_audio(const std::shared_ptr<FileSource>& source,std::size_t limit,unsigned selection){
    Stream input;input.value.Attach(new VideoStream(source));input.length=source->length;
    AvInput format;
    format.open(&input,Stream::read,Stream::seek,
        "wav,flac,mp3,aac,mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,ogg,asf,aiff,ape,wv,ac3,eac3,dts,caf,au,amr,tta,tak,dsf,dff,loas,avi,mpeg,mpegts,rm,mpc,mpc8,acm,voc");
    const int stream=select_stream(*format.format,AVMEDIA_TYPE_AUDIO);
    AvDecoder decoder;decoder.open(format.format->streams[stream]->codecpar);
    std::unique_ptr<media::AudioFingerprintBuilder> builder;
    Resampler resampler;
    Layout layout;
    int rate=0,channels=0,format_id=-1;
    std::uint64_t sample_count=0;
    decoder.decode(format.format,stream,[&](const AVFrame& frame){
        if(frame.sample_rate<8000||frame.sample_rate>192000||frame.ch_layout.nb_channels<1||
            frame.ch_layout.nb_channels>static_cast<int>(media::audio_channel_limit)||frame.nb_samples<=0||frame.nb_samples>262144||
            !frame.extended_data)throw std::runtime_error("Audio frame exceeds geometry policy");
        if(!builder){
            rate=frame.sample_rate;channels=frame.ch_layout.nb_channels;format_id=frame.format;
            if(selection>static_cast<unsigned>(channels))throw std::runtime_error("Audio channel unavailable");
            avcheck(av_channel_layout_copy(&layout.value,&frame.ch_layout),"Copy audio layout");
            builder=std::make_unique<media::AudioFingerprintBuilder>(static_cast<unsigned>(rate),selection?1u:static_cast<unsigned>(channels),limit);
            avcheck(swr_alloc_set_opts2(&resampler.value,&layout.value,AV_SAMPLE_FMT_DBL,rate,
                &layout.value,static_cast<AVSampleFormat>(format_id),rate,0,nullptr),"Configure PCM conversion");
            avcheck(swr_init(resampler.value),"Initialize PCM conversion");
        }
        if(frame.sample_rate!=rate||frame.ch_layout.nb_channels!=channels||frame.format!=format_id||
           av_channel_layout_compare(&layout.value,&frame.ch_layout)!=0)
            throw std::runtime_error("Audio format changed midstream");
        const auto capacity=static_cast<std::size_t>(frame.nb_samples)*static_cast<std::size_t>(channels);
        if(capacity>16u*1024u*1024u/sizeof(double))throw std::runtime_error("PCM frame exceeds budget");
        std::vector<double> pcm(capacity);
        std::uint8_t* destination[]{reinterpret_cast<std::uint8_t*>(pcm.data())};
        std::array<const std::uint8_t*,media::audio_channel_limit> planes{};
        const int plane_count=av_sample_fmt_is_planar(static_cast<AVSampleFormat>(format_id))?channels:1;
        for(int index=0;index<plane_count;++index){
            planes[static_cast<std::size_t>(index)]=frame.extended_data[index];
            if(!planes[static_cast<std::size_t>(index)])throw std::runtime_error("Missing audio plane");
        }
        const int converted=swr_convert(resampler.value,destination,frame.nb_samples,planes.data(),frame.nb_samples);
        avcheck(converted,"Convert audio to normalized float64");
        if(converted!=frame.nb_samples||swr_get_delay(resampler.value,rate)!=0)
            throw std::runtime_error("Unexpected audio conversion delay");
        sample_count+=static_cast<std::uint64_t>(converted);
        if(sample_count>static_cast<std::uint64_t>(rate)*7200)throw std::runtime_error("Audio duration exceeds policy");
        // The established evidence wire range is [-1,1]. Preserve sub-PCM16
        // precision, but explicitly apply full-scale limiting to decoder
        // overshoot until an unbounded floating-point evidence version exists.
        for(auto& sample:pcm){
            if(!std::isfinite(sample))throw std::runtime_error("Non-finite decoded audio sample");
            sample=std::clamp(sample,-1.,1.);
        }
        if(!selection){
            builder->append_normalized(pcm);
        }else{
            std::vector<double> selected(static_cast<std::size_t>(converted));
            for(int index=0;index<converted;++index)
                selected[static_cast<std::size_t>(index)]=pcm[static_cast<std::size_t>(index)*static_cast<std::size_t>(channels)+selection-1];
            builder->append_normalized(selected);
        }
    });
    if(!builder)throw std::runtime_error("No decoded audio samples");
    return builder->finish();
}
}
