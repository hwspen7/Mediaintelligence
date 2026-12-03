#pragma once
#include "storage_engine/file_reader.hpp"
#include "audio_processing/audio_channel_quality.hpp"
#include <algorithm>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>
#include <stdexcept>
namespace media {
inline constexpr unsigned audio_rate=8000,audio_window=1024,audio_hop=128,audio_bands=32;
inline constexpr std::size_t audio_frame_limit=400000;
inline constexpr unsigned audio_hop_ms=1000*audio_hop/audio_rate;
inline constexpr std::size_t audio_min_matches=1024/audio_hop_ms;
struct AudioFrame {std::array<std::uint8_t,audio_bands> bands{};std::uint16_t peak{};bool informative{};};
enum class AudioSampleDomain : std::uint32_t { pcm16=0, normalized_float64=1 };
struct AudioObservation {
    FileIdentity identity;
    unsigned source_rate{},channels{};
    std::uint64_t input_frames{};
    std::vector<AudioFrame> frames;
    std::uint64_t clipped_samples{},total_samples{};
    double rms{},peak_amplitude{};
    ChannelQualityEvidence channel_quality{};
    AudioSampleDomain sample_domain=AudioSampleDomain::pcm16;
};
class AudioFingerprintBuilder {
    unsigned rate_,channels_;
    std::size_t limit_;
    AudioSampleDomain domain_;
    double amplitude_limit_;
    unsigned phase_{},accum_count_{};
    double accum_{};
    std::uint64_t input_{},clipped_{};
    double square_sum_{},peak_amplitude_{};
    std::vector<double> window_;
    std::vector<AudioFrame> frames_;
    ChannelQualityBuilder channel_quality_;
    void emit(){
        std::array<std::complex<double>,audio_window> spectrum{};
        double energy{};
        for(unsigned i=0;i<audio_window;++i){
            const auto v=window_[i]*(.5-.5*std::cos(2*std::numbers::pi*i/(audio_window-1)));
            spectrum[i]=v;energy+=v*v;
        }
        for(unsigned i=1,j=0;i<audio_window;++i){
            unsigned bit=audio_window>>1;
            for(;j&bit;bit>>=1)j^=bit;
            j^=bit;if(i<j)std::swap(spectrum[i],spectrum[j]);
        }
        for(unsigned len=2;len<=audio_window;len*=2){
            const auto step=std::polar(1.,-2*std::numbers::pi/len);
            for(unsigned base=0;base<audio_window;base+=len){
                std::complex<double> w{1,0};
                for(unsigned j=0;j<len/2;++j){
                    const auto u=spectrum[base+j],v=w*spectrum[base+j+len/2];
                    spectrum[base+j]=u+v;spectrum[base+j+len/2]=u-v;w*=step;
                }
            }
        }
        AudioFrame f;
        std::array<double,audio_bands> power{};double total{};
        // Uniform frequency bands of 125 Hz, omitting DC and Nyquist.
        for(unsigned i=1;i<audio_window/2;++i){
            const auto value=std::norm(spectrum[i]);power[i/(audio_window/(2*audio_bands))]+=value;total+=value;
        }
        f.informative=energy>1e-7&&total>1e-7;
        if(f.informative){
            unsigned peak=1;
            for(unsigned i=2;i<audio_window/2;++i)if(std::norm(spectrum[i])>std::norm(spectrum[peak]))peak=i;
            f.peak=static_cast<std::uint16_t>(peak);
        }
        if(f.informative)for(unsigned i=0;i<audio_bands;++i)
            f.bands[i]=static_cast<std::uint8_t>(std::lround(255*std::sqrt(power[i]/total)));
        if(frames_.size()>=limit_)throw std::runtime_error("Audio fingerprint budget exceeded");
        frames_.push_back(f);
        window_.erase(window_.begin(),window_.begin()+audio_hop);
    }
    void append_frame(const std::array<double,audio_channel_limit>& values){
        // Validate the whole frame before updating state. PCM16 and normalized
        // floating point share identical quality and fingerprint calculations.
        for(unsigned c=0;c<channels_;++c)
            if(!std::isfinite(values[c])||std::abs(values[c])>amplitude_limit_)
                throw std::invalid_argument("Invalid normalized PCM sample");
        double mono{};
        for(unsigned c=0;c<channels_;++c){
            const auto value=values[c];
            mono+=value;square_sum_+=value*value;
            peak_amplitude_=std::max(peak_amplitude_,std::abs(value));
            if(std::abs(value)>=32760./32768.)++clipped_;
        }
        channel_quality_.append(values);
        ++input_;accum_+=mono/channels_;++accum_count_;phase_+=audio_rate;
        if(phase_>=rate_){
            phase_-=rate_;window_.push_back(accum_/accum_count_);accum_=0;accum_count_=0;
            if(window_.size()==audio_window)emit();
        }
    }
public:
    AudioFingerprintBuilder(unsigned rate,unsigned channels,std::size_t limit=audio_frame_limit,
        AudioSampleDomain domain=AudioSampleDomain::pcm16):rate_(rate),channels_(channels),limit_(limit),domain_(domain),
        amplitude_limit_(domain==AudioSampleDomain::normalized_float64?audio_float_amplitude_limit:1.),
        channel_quality_(rate,channels,amplitude_limit_){
        if(rate<audio_rate||rate>192000||!channels||channels>8||!limit||limit>audio_frame_limit||
           (domain!=AudioSampleDomain::pcm16&&domain!=AudioSampleDomain::normalized_float64))
            throw std::invalid_argument("Unsupported PCM geometry or budget");
        window_.reserve(audio_window);
    }
    // Interleaved signed 16-bit little-endian PCM. Box anti-aliasing is
    // bounded and deterministic; not a mastering-quality resampler.
    void append(std::span<const std::byte> pcm,std::stop_token stop={}){
        const auto stride=2u*channels_;
        if(pcm.size()%stride)throw std::invalid_argument("Misaligned PCM");
        for(std::size_t i=0;i<pcm.size();i+=stride){
            if((i&4095u)==0&&stop.stop_requested())throw Cancelled{};
            std::array<double,audio_channel_limit> values{};
            for(unsigned c=0;c<channels_;++c){
                const auto raw=std::to_integer<unsigned>(pcm[i+2*c])|(std::to_integer<unsigned>(pcm[i+2*c+1])<<8);
                const auto signed_value=raw>=32768?static_cast<int>(raw)-65536:static_cast<int>(raw);
                values[c]=signed_value/32768.;
            }
            append_frame(values);
        }
    }
    // Interleaved normalized doubles, without a PCM16 intermediate. The
    // constructor explicitly sets the permitted domain; no sample is saturated.
    void append_normalized(std::span<const double> pcm,std::stop_token stop={}){
        if(pcm.size()%channels_)throw std::invalid_argument("Misaligned normalized PCM");
        for(std::size_t i=0;i<pcm.size();i+=channels_){
            if((i/channels_)%1024==0&&stop.stop_requested())throw Cancelled{};
            std::array<double,audio_channel_limit> values{};
            std::copy_n(pcm.begin()+static_cast<std::ptrdiff_t>(i),channels_,values.begin());
            append_frame(values);
        }
    }
    [[nodiscard]] AudioObservation finish(){
        if(!input_||frames_.empty())throw std::runtime_error("Insufficient audio samples");
        const auto total=input_*channels_;
        return {{},rate_,channels_,input_,std::move(frames_),clipped_,total,
            std::sqrt(square_sum_/static_cast<double>(total)),peak_amplitude_,channel_quality_.finish(),domain_};
    }
};
inline double audio_similarity(const AudioFrame& a,const AudioFrame& b){
    if(!a.informative||!b.informative||std::abs(static_cast<int>(a.peak)-static_cast<int>(b.peak))>2)return 0;
    double ab{},aa{},bb{};
    for(unsigned i=0;i<audio_bands;++i){
        const double x=a.bands[i],y=b.bands[i];ab+=x*y;aa+=x*x;bb+=y*y;
    }
    return aa>0&&bb>0?std::clamp(ab/std::sqrt(aa*bb),0.,1.):0.;
}
struct AudioMatch{
    std::size_t left_first{},right_first{},matched{};
    double mean_similarity{},left_coverage{},right_coverage{};
    bool verified{};
};
inline AudioMatch compare_audio(const AudioObservation& a,const AudioObservation& b,std::stop_token stop={}){
    if(a.frames.empty()||b.frames.empty()||a.frames.size()>audio_frame_limit||b.frames.size()>audio_frame_limit)
        throw std::invalid_argument("Invalid audio observation");
    const auto n=a.frames.size(),m=b.frames.size();
    std::map<int,unsigned> votes;
    // Query both directions so a short excerpt of a long recording can
    // supply anchors rather than relying on sparse anchors in the long file.
    const auto retrieve=[&](const AudioObservation& query,const AudioObservation& corpus,bool reverse){
        std::array<std::vector<std::size_t>,audio_window/2> postings;
        for(std::size_t j=0;j<corpus.frames.size();++j){
            const auto& frame=corpus.frames[j];
            if(frame.informative){if(!frame.peak||frame.peak>=postings.size())throw std::invalid_argument("Invalid audio peak");postings[frame.peak].push_back(j);}
        }
        const auto anchors=std::min<std::size_t>(64,query.frames.size());
        for(std::size_t k=0;k<anchors;++k){
            if(stop.stop_requested())throw Cancelled{};
            const auto i=k*query.frames.size()/anchors;
            const auto& frame=query.frames[i];
            if(!frame.informative)continue;
            if(!frame.peak||frame.peak>=postings.size())throw std::invalid_argument("Invalid audio peak");
            const auto begin=std::max(1,static_cast<int>(frame.peak)-2);
            const auto end=std::min(static_cast<int>(postings.size())-1,static_cast<int>(frame.peak)+2);
            for(int peak=begin;peak<=end;++peak)for(const auto j:postings[static_cast<std::size_t>(peak)]){
                if(stop.stop_requested())throw Cancelled{};
                if(audio_similarity(frame,corpus.frames[j])>=.97){
                    const auto offset=static_cast<int>(j)-static_cast<int>(i);
                    ++votes[reverse?-offset:offset];
                }
            }
        }
    };
    retrieve(a,b,false);retrieve(b,a,true);
    std::vector<std::pair<int,unsigned>> offsets(votes.begin(),votes.end());
    std::sort(offsets.begin(),offsets.end(),[](const auto& x,const auto& y){
        return x.second!=y.second?x.second>y.second:x.first<y.first;
    });
    if(offsets.size()>16)offsets.resize(16);
    AudioMatch best;
    for(const auto& [offset,vote]:offsets){
        if(vote<2)continue;
        const auto ia=static_cast<std::size_t>(std::max(0,-offset)),ib=static_cast<std::size_t>(std::max(0,offset));
        if(ia>=n||ib>=m)continue;
        std::size_t run{},begin{},gap{};double sum{};
        std::array<bool,audio_bands> occupied{};
        for(std::size_t k=0;k<std::min(n-ia,m-ib);++k){
            if(stop.stop_requested())throw Cancelled{};
            const auto score=audio_similarity(a.frames[ia+k],b.frames[ib+k]);
            // Compression priming and sub-hop phase errors may perturb
            // windows straddling a spectral transition. Bridge at most two
            // consecutive failures, but never count them as matches.
            if(score<.95){
                if(++gap>2){run=0;sum=0;occupied.fill(false);gap=0;}
                continue;
            }
            if(!run)begin=k;
            gap=0;
            ++run;sum+=score;
            const auto& f=a.frames[ia+k].bands;
            occupied[static_cast<std::size_t>(std::max_element(f.begin(),f.end())-f.begin())]=true;
            const auto span=k-begin+1;
            if(run<audio_min_matches||run*10<span*9||
               std::count(occupied.begin(),occupied.end(),true)<3||run<=best.matched)continue;
            best={ia+begin,ib+begin,run,sum/static_cast<double>(run),static_cast<double>(run)/static_cast<double>(n),
                static_cast<double>(run)/static_cast<double>(m),true};
        }
    }
    return best;
}
}
