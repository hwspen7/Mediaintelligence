#include "audio_processing/audio_intelligence.hpp"
#include "video_processing/video_p010.hpp"
#include "video_processing/hevc_sps_color.hpp"
#include "perceptual_quality/quality_analysis.hpp"
#include "perceptual_quality/perceptual_reference.hpp"
#include "video_processing/long_video_review.hpp"
#include "video_processing/variable_speed_review.hpp"
#include "video_processing/edit_review.hpp"
#include "video_processing/video_edit_keys.hpp"
#include "video_processing/temporal_diagnostics.hpp"
#include "perceptual_quality/natural_statistics.hpp"
#include <iostream>
#include <numbers>
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class F>void reject(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("Invalid operation accepted");}
std::vector<std::byte> pcm(double gain,bool other){
    std::vector<std::byte> out;
    for(unsigned i=0;i<65536;++i){
        const auto section=i/2048;
        const double hz=200+static_cast<double>((section*137u)%2200u)+(other?67:0);
        const auto v=static_cast<int>(std::lround(gain*std::sin(2*std::numbers::pi*hz*i/8000)*32767));
        const auto bits=static_cast<unsigned>(v)&65535u;
        out.push_back(static_cast<std::byte>(bits&255));out.push_back(static_cast<std::byte>(bits>>8));
    }
    return out;
}
media::AudioObservation audio(std::span<const std::byte> data){
    media::AudioFingerprintBuilder builder(8000,1);
    builder.append(data.first(4096));builder.append(data.subspan(4096));return builder.finish();
}
}
int main(){
    try{
        constexpr std::array sps0{std::byte{0x42},std::byte{0x01},std::byte{0x01},std::byte{0x02},std::byte{0x20},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x90},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x1e},std::byte{0xa0},std::byte{0x20},std::byte{0x81},std::byte{0x04},std::byte{0xd9},std::byte{0x65},std::byte{0x66},std::byte{0x92},std::byte{0x4c},std::byte{0xaf},std::byte{0x01},std::byte{0x6a},std::byte{0x02},std::byte{0x02},std::byte{0x02},std::byte{0x08},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x08},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x08},std::byte{0x40}};
        constexpr std::array sps1{std::byte{0x42},std::byte{0x01},std::byte{0x01},std::byte{0x02},std::byte{0x20},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x90},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x1e},std::byte{0xa0},std::byte{0x20},std::byte{0x81},std::byte{0x04},std::byte{0xd9},std::byte{0x65},std::byte{0x66},std::byte{0x92},std::byte{0x4c},std::byte{0xaf},std::byte{0x01},std::byte{0x6a},std::byte{0x12},std::byte{0x20},std::byte{0x12},std::byte{0x08},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x08},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x08},std::byte{0x40}};
        constexpr std::array sps2{std::byte{0x42},std::byte{0x01},std::byte{0x01},std::byte{0x02},std::byte{0x20},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x90},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x1e},std::byte{0xa0},std::byte{0x20},std::byte{0x81},std::byte{0x04},std::byte{0xd9},std::byte{0x65},std::byte{0x66},std::byte{0x92},std::byte{0x4c},std::byte{0xaf},std::byte{0x01},std::byte{0x6a},std::byte{0x12},std::byte{0x24},std::byte{0x12},std::byte{0x08},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x08},std::byte{0x00},std::byte{0x00},std::byte{0x03},std::byte{0x00},std::byte{0x08},std::byte{0x40}};
        const auto sdr=media::parse_hevc_sps_color(sps0),pq=media::parse_hevc_sps_color(sps1),
            hlg=media::parse_hevc_sps_color(sps2);
        require(sdr.depth==10&&sdr.transfer==1&&sdr.matrix==1&&sdr.primaries==1&&sdr.full_range==false,
            "HEVC SDR10 SPS VUI");
        require(pq.depth==10&&pq.transfer==16&&pq.matrix==9&&pq.primaries==9&&pq.full_range==false,
            "HEVC PQ SPS VUI");
        require(hlg.depth==10&&hlg.transfer==18&&hlg.matrix==9&&hlg.primaries==9&&hlg.full_range==false,
            "HEVC HLG SPS VUI");
        reject([&]{static_cast<void>(media::parse_hevc_sps_color(std::span(sps1).first(10)));});
        using media::VideoYuvMatrix;using media::VideoYuvRange;using media::VideoTransfer;
        const media::VideoYuvColor color{VideoYuvMatrix::bt709,VideoYuvRange::limited};
        constexpr unsigned w=64,h=64,pitch=w*2;
        const auto geometry=media::video_geometry(w,h);
        std::vector<std::byte> p010(pitch*h*3/2);
        const auto word=[&](std::size_t i,unsigned value){
            p010[i]=static_cast<std::byte>((value<<6)&255);
            p010[i+1]=static_cast<std::byte>(value>>2);
        };
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)word(y*pitch+2*x,x<w/2?64:940);
        for(std::size_t i=pitch*h;i<p010.size();i+=2)word(i,512);
        const auto grid=media::video_p010_grid(p010,pitch,geometry,color,VideoTransfer::sdr);
        require(grid[0]==std::byte{0}&&grid[7*3]==std::byte{255},"P010 limited black and white");
        auto damaged=p010;damaged[0]=std::byte{1};
        reject([&]{static_cast<void>(media::video_p010_grid(damaged,pitch,geometry,color,VideoTransfer::sdr));});
        require(std::abs(media::hdr_linear(1,VideoTransfer::pq)-10000)<.01&&
            std::abs(media::hdr_linear(1,VideoTransfer::hlg)-1000)<.01,"HDR transfer endpoints");
        const auto hdr=media::p010_proxy({.5,.5,.5},VideoYuvMatrix::bt2020,VideoTransfer::pq);
        const auto dark=media::p010_linear({.1,.1,.1},VideoYuvMatrix::bt2020,VideoTransfer::pq);
        const auto bright=media::p010_linear({.9,.9,.9},VideoYuvMatrix::bt2020,VideoTransfer::pq);
        const auto middle=media::p010_linear({.5,.5,.5},VideoYuvMatrix::bt2020,VideoTransfer::pq);
        require((dark[0]+bright[0])/2>middle[0]*5,"HDR transfer must precede linear averaging");
        const auto scene=media::p010_linear({.7,.4,.2},VideoYuvMatrix::bt2020,VideoTransfer::hlg);
        require(std::abs(scene[0]/scene[1]-media::hlg_scene(.7)/media::hlg_scene(.4))<1e-9,"HLG common luminance gain");
        require(hdr[0]==hdr[1]&&hdr[1]==hdr[2]&&hdr[0]>0&&hdr[0]<255,"HDR gray proxy");
        const auto raw=pcm(.6,false),gain=pcm(.25,false),different=pcm(.6,true);
        const auto a=audio(raw),b=audio(gain),c=audio(different);
        require(a.total_samples==65536&&a.clipped_samples==0&&a.rms>.40&&a.rms<.45&&a.peak_amplitude>.59&&a.peak_amplitude<.61,
            "Actual PCM amplitude statistics");
        {
            // A one-LSB signed PCM24 signal is strictly below PCM16 resolution.
            // Direct high-precision processing must not quantize it to zero.
            constexpr double lsb=1./8388608.;
            std::vector<double> quiet(8000,lsb);
            media::AudioFingerprintBuilder normalized(8000,1);
            normalized.append_normalized(std::span<const double>(quiet).first(1234));
            normalized.append_normalized(std::span<const double>(quiet).subspan(1234));
            const auto precise=normalized.finish();
            require(precise.input_frames==8000&&precise.clipped_samples==0&&
                std::abs(precise.rms-lsb)<1e-15&&std::abs(precise.peak_amplitude-lsb)<1e-15&&
                std::abs(precise.channel_quality.channel[0].rms-lsb)<1e-15,"Sub-PCM16 amplitude preservation");
            media::AudioFingerprintBuilder float64(8000,1,media::audio_frame_limit,media::AudioSampleDomain::normalized_float64);
            float64.append_normalized(quiet);
            const auto high_precision=float64.finish();
            std::vector<std::byte> encoded(media::audio_wire_header+high_precision.frames.size()*media::audio_wire_frame+media::audio_quality_bytes);
            require(media::write_audio_samples(encoded,high_precision)==encoded.size(),"Exact audio wire extent");
            const auto roundtrip=media::parse_audio_samples(encoded);
            require(roundtrip.rms==high_precision.rms&&roundtrip.peak_amplitude==lsb&&
                roundtrip.channel_quality.channel[0].rms==high_precision.channel_quality.channel[0].rms&&
                roundtrip.sample_domain==media::AudioSampleDomain::normalized_float64,"Lossless binary64 audio evidence");
            // Inject a quiet NaN bit pattern into authenticated payload fields;
            // the independent parser must reject it, not propagate NaN.
            media::wire_write(encoded,28,0);media::wire_write(encoded,32,0x7ff80000u);
            bool corrupt_rejected=false;
            try{static_cast<void>(media::parse_audio_samples(encoded));}catch(const std::invalid_argument&){corrupt_rejected=true;}
            require(corrupt_rejected,"Reject non-finite audio wire evidence");
            media::AudioFingerprintBuilder overshoot(8000,1,media::audio_frame_limit,media::AudioSampleDomain::normalized_float64);
            std::vector<double> above(8000,1.25);overshoot.append_normalized(above);
            const auto loud=overshoot.finish();
            require(loud.rms==1.25&&loud.peak_amplitude==1.25&&loud.clipped_samples==8000&&
                loud.channel_quality.channel[0].block_rms_min==1.25,"Preserve bounded over-full-scale audio");
            encoded.resize(media::audio_wire_header+loud.frames.size()*media::audio_wire_frame+media::audio_quality_bytes);
            static_cast<void>(media::write_audio_samples(encoded,loud));
            require(media::parse_audio_samples(encoded).rms==1.25,"Over-full-scale wire roundtrip");
            media::AudioFingerprintBuilder invalid(8000,2);
            bool rejected=false;
            try{const std::array<double,2> frame{0.,2.};invalid.append_normalized(frame);}
            catch(const std::invalid_argument&){rejected=true;}
            require(rejected,"Invalid normalized sample rejection");
            std::vector<double> valid(16000,.125);
            invalid.append_normalized(valid);
            const auto after=invalid.finish();
            require(after.input_frames==8000&&after.rms==.125,"Invalid frame does not contaminate evidence");
        }
        media::ChannelQualityBuilder channel_test(8000,2);
        for(unsigned frame=0;frame<8000;++frame){
            const auto value=frame%2?.5:-.5;
            channel_test.append({value,-value});
        }
        const auto channel_evidence=channel_test.finish();
        require(channel_evidence.channels==2&&channel_evidence.frames==8000&&channel_evidence.downmix_rms==0&&
            channel_evidence.correlation[1]==-1&&channel_evidence.channel[0].rms==.5&&
            channel_evidence.channel[1].difference_rms==1,"Antiphase channel diagnostics without downmix loss");
        const auto match=media::compare_audio(a,b);
        require(match.verified&&match.left_coverage>.95&&match.mean_similarity>.99,"Gain invariant audio");
        const auto cropped=audio(std::span(raw).subspan(2048*2));
        const auto partial=media::compare_audio(a,cropped);
        require(partial.verified&&partial.left_first==2048/media::audio_hop&&partial.right_first==0&&partial.right_coverage>.95,
            "Offset audio partial");
        require(!media::compare_audio(a,c).verified,"Different frequency sequence");
        // Non-integral codec priming offset: 1024 input samples at 48 kHz
        // corresponds to roughly 171 samples at the fingerprint rate.
        for(const auto delay:{32u,64u,85u,128u,171u,256u,341u,427u}){
            std::vector<std::byte> delayed(delay*2,std::byte{0});
            delayed.insert(delayed.end(),raw.begin(),raw.end());
            const auto d=media::compare_audio(a,audio(delayed));
            require(d.verified&&d.left_coverage>=.75&&d.mean_similarity>=.95,
                "Sub-hop delayed audio correspondence");
            require(!media::compare_audio(c,audio(delayed)).verified,"Delayed unrelated audio rejected");
        }
        std::vector<std::byte> silent(raw.size());
        require(!media::compare_audio(audio(silent),audio(silent)).verified,"Reject silent fingerprint");
        std::vector<std::byte> sharp(64*64*3),flat(sharp.size(),std::byte{128});
        for(unsigned y=0;y<64;++y)for(unsigned x=0;x<64;++x)for(unsigned k=0;k<3;++k)
            sharp[(y*64+x)*3+k]=static_cast<std::byte>((x/8)%2?220:30);
        const auto q1=media::analyze_pixels({64,64,sharp}),q0=media::analyze_pixels({64,64,flat});
        require(q1.laplacian_energy>q0.laplacian_energy&&q1.block_ratio>10&&q0.clipped_fraction==0,
            "Image quality structure and block proxy");
        require(media::normalized_block_excess(0.)==0.&&media::normalized_block_excess(1.)==0.&&
            media::normalized_block_excess(3.)==.5&&media::normalized_block_excess(q1.block_ratio)<1.,
            "Bounded block diagnostic");
        reject([]{static_cast<void>(media::normalized_block_excess(-1.));});
        const auto sharp_diag=media::perceptual_diagnostics(64,64,[](unsigned x,unsigned){return x<32?.2:.8;});
        const auto soft_diag=media::perceptual_diagnostics(64,64,[](unsigned x,unsigned){return .2+.6*std::clamp((static_cast<double>(x)-24)/16,0.,1.);});
        require(sharp_diag.blur_support>0&&soft_diag.blur_support>0&&soft_diag.blur>sharp_diag.blur+.3,
            "Perceptual reblur ordering");
        const auto weak=media::perceptual_diagnostics(128,128,[](unsigned x,unsigned){return (x/8)%2?.46:.40;});
        const auto strong=media::perceptual_diagnostics(128,128,[](unsigned x,unsigned){return (x/8)%2?.8:.2;});
        require(weak.weak_grid>.5&&weak.grid_support>.9&&strong.weak_grid==0,
            "Weak block phase versus high-contrast natural structure");
        constexpr unsigned qw=192,qh=192;
        std::vector<float> clean(qw*qh),degraded(qw*qh);
        for(unsigned y=0;y<qh;++y)for(unsigned x=0;x<qw;++x){
            const auto value=.5+.2*std::sin(x*.13)+.2*std::cos(y*.17);
            const auto p=static_cast<std::size_t>(y)*qw+x;
            clean[p]=static_cast<float>(value);
            degraded[p]=static_cast<float>(std::clamp(value+((x+y)%2?.08:-.08),0.,1.));
        }
        const auto identical=media::compare_luma_quality(clean,clean,qw,qh);
        const auto distorted=media::compare_luma_quality(clean,degraded,qw,qh);
        require(identical.mse==0&&!identical.psnr_db&&std::abs(identical.ssim-1)<1e-10&&identical.ms_ssim&&
            std::abs(*identical.ms_ssim-1)<1e-10&&identical.gmsd<1e-7,"Reference identity");
        require(distorted.psnr_db&&*distorted.psnr_db>20&&*distorted.psnr_db<24&&distorted.ssim<.95&&
            distorted.ms_ssim&&*distorted.ms_ssim<1,"Reference perceptual loss");
        media::VideoObservation left;left.period_ms=1000;
        std::uint32_t rng=1009;
        for(unsigned i=0;i<100;++i){
            media::VideoSample frame;frame.frame.milliseconds=i*1000ull;frame.actual_milliseconds=i*1000;
            frame.frame.grid.width=64;frame.frame.grid.height=64;
            for(auto& v:frame.frame.grid.values){rng=rng*1664525u+1013904223u;v=static_cast<float>(rng%1000)/1000.f;}
            for(auto& v:frame.detail.luma){rng=rng*1664525u+1013904223u;v=static_cast<float>(rng%1000)/1000.f;}
            frame.has_detail=true;left.samples.push_back(frame);
        }
        media::VideoObservation right;right.period_ms=1000;
        for(unsigned i=0;i<100;){
            auto sample=left.samples[i];
            const auto t=static_cast<unsigned>(right.samples.size())*1000;
            sample.frame.milliseconds=t;sample.actual_milliseconds=t;right.samples.push_back(sample);
            i+=1+(i/15)%4;
        }
        const auto warp=media::review_variable_speed(left,right);
        require(warp.attempted&&!warp.review.segments.empty()&&
            warp.review.segments.front().matched==right.samples.size()&&warp.review.right_coverage==1.,
            "Variable speed alignment");
        const auto zero_budget=media::review_variable_speed(left,right,0);
        require(zero_budget.attempted&&zero_budget.band_limited&&zero_budget.review.search_incomplete&&
            zero_budget.checked_cells==0&&zero_budget.review.segments.empty(),"Zero candidate budget is incomplete");
        const auto transition_starved=media::review_variable_speed(left,right,262144,{},1);
        require(transition_starved.band_limited&&transition_starved.review.search_incomplete&&
            transition_starved.alignment_work<=1,"Transition budget is incomplete");
        const auto tiny_budget=media::review_variable_speed(left,right,1);
        require(tiny_budget.band_limited&&tiny_budget.checked_cells==1,"Alignment work exhaustion explicitly reported");
        media::VideoObservation offset;offset.period_ms=1000;
        for(unsigned i=21;i<100;i+=11){
            auto sample=left.samples[i];const auto t=static_cast<unsigned>(offset.samples.size())*1000;
            sample.frame.milliseconds=t;sample.actual_milliseconds=t;offset.samples.push_back(sample);
        }
        const auto sparse=media::review_variable_speed(left,offset);
        require(!sparse.band_limited&&!sparse.review.segments.empty()&&sparse.review.segments.front().matched==offset.samples.size()&&
            sparse.review.segments.front().left_first==21,"Off-origin high-rate partial match");
        media::VideoObservation reordered;reordered.period_ms=1000;
        for(const auto start:{70u,10u})for(unsigned j=start;j<start+10;++j){
            auto sample=left.samples[j];const auto t=static_cast<unsigned>(reordered.samples.size())*1000;
            sample.frame.milliseconds=t;sample.actual_milliseconds=t;reordered.samples.push_back(sample);
        }
        const auto edits=media::review_variable_speed(left,reordered);
        require(!edits.band_limited&&edits.review.segments.size()==2&&edits.review.right_coverage==1.&&
            edits.review.segments[0].left_first==10&&edits.review.segments[0].right_first==10&&
            edits.review.segments[1].left_first==70&&edits.review.segments[1].right_first==0,
            "Reordered variable segments without double counting");
        media::VideoObservation many;many.period_ms=1000;
        for(const auto start:{84u,72u,60u,48u,36u,24u,12u,0u})for(unsigned j=start;j<start+6;++j){
            auto sample=left.samples[j];const auto t=static_cast<unsigned>(many.samples.size())*many.period_ms;
            sample.frame.milliseconds=t;sample.actual_milliseconds=t;many.samples.push_back(sample);
        }
        const auto multi=media::review_variable_speed(left,many);
        require(!multi.band_limited&&multi.review.segments.size()==8&&multi.review.right_verified_coverage==1.&&
            multi.review.right_coverage==1.,"More than four disjoint edits");
        media::VideoObservation reuse;reuse.period_ms=1000;
        for(const auto index:{5u,6u,7u,8u,8u,7u,6u,5u,5u,6u,7u,8u}){
            auto sample=left.samples[index];const auto t=static_cast<unsigned>(reuse.samples.size())*1000;
            sample.frame.milliseconds=t;sample.actual_milliseconds=t;reuse.samples.push_back(sample);
        }
        const auto key_a=media::video_edit_keys(left.samples[5]);
        require(!key_a.empty()&&key_a==media::video_edit_keys(reuse.samples[0]),"Content-bound edit retrieval keys");
        const auto edit=media::review_edits(left,reuse);
        require(!edit.incomplete&&edit.segments.size()==3&&edit.segments[1].reverse&&
            edit.target_verified_coverage==1.&&std::abs(edit.source_verified_coverage-.04)<1e-12,
            "Reverse edit and repeated source reuse");
        require(media::review_edits(left,reuse,1).incomplete,"Edit pair budget");
        for(std::size_t insufficient_budget:{0u,1u,2u}){
            const auto limited_edit=media::review_edits(left,reuse,262144,insufficient_budget);
            require(limited_edit.incomplete&&limited_edit.segments.empty()&&limited_edit.geometry_seed_checks==0&&
                limited_edit.pair_checks==0&&limited_edit.transition_checks==0,"Edit transition budget fails before unusable retrieval");
        }
        auto rotated=reuse;
        rotated.samples.resize(4);
        for(auto& sample:rotated.samples){
            const auto rgb=sample.frame.grid;
            const auto detail=sample.detail;
            for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)
                for(unsigned channel=0;channel<3;++channel)
                    sample.frame.grid.values[(y*8+x)*3+channel]=rgb.values[(x*8+7-y)*3+channel];
            for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x)
                sample.detail.luma[y*32+x]=detail.luma[x*32+31-y];
        }
        // A sparse search on a timeline whose dense 7-mode matrix exceeds the budget.
        media::VideoObservation long_edit;long_edit.period_ms=1000;
        for(unsigned i=0;i<1600;++i){
            auto sample=left.samples[i%100];
            if(i>=100&&i<1500){
                for(auto& v:sample.frame.grid.values){rng=rng*1664525u+1013904223u;v=static_cast<float>(rng%1000)/1000.f;}
                for(auto& v:sample.detail.luma){rng=rng*1664525u+1013904223u;v=static_cast<float>(rng%1000)/1000.f;}
            }
            sample.frame.milliseconds=i*1000ull;sample.actual_milliseconds=i*1000;long_edit.samples.push_back(sample);
        }
        const auto sparse_edit=media::review_edits(long_edit,reuse,1048576);
        require(sparse_edit.approximate_retrieval&&!sparse_edit.incomplete&&sparse_edit.target_verified_coverage==1.,
            "Sparse long edit retrieval");
        // Exact optimization must allow a shorter prefix chain instead of
        // committing only to the longest chain ending at a target anchor.
        media::EditReview oracle;std::vector<media::edit_detail::Anchor> aa;
        for(unsigned j=0;j<4;++j)aa.push_back({j,j,media::EditSpatial::full,1.});
        for(unsigned j=4;j<8;++j)aa.push_back({20+j,j,media::EditSpatial::rotate90,1.});
        media::edit_detail::optimize(left,left,aa,oracle,100000,{});
        require(oracle.segments.size()==2&&std::abs(oracle.target_verified_coverage-.08)<1e-12,"Global anchor DAG segment switch");
        // Verify spatial evidence separately from approximate retrieval.
        // A broad, dynamic watermark can be masked by distributed tiles.
        auto overlay=left.samples[5].detail;
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<16;++x)overlay.luma[y*32+x]=.95f;
        const auto masked=media::edit_geometry::verify_warp(left.samples[5].detail,overlay,media::edit_geometry::identity);
        require(masked.verified&&masked.support>=.70,"Distributed watermark evidence");
        require(!media::edit_geometry::verify_warp(left.samples[5].detail,left.samples[6].detail,media::edit_geometry::identity).verified,
            "Unrelated warp rejection");
        auto warped_detail=left.samples[5].detail;
        for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x)
            warped_detail.luma[y*32+x]=left.samples[5].detail.luma[y*32+std::min(x+2,31u)];
        const media::edit_geometry::H translated{1,0,-2./32,0,1,0,0,0,1};
        require(media::edit_geometry::verify_warp(left.samples[5].detail,warped_detail,translated).verified,
            "Noncentral translation independent warp evidence");
        const media::edit_geometry::H singular{0,0,0,0,0,0,0,0,1};
        require(!media::edit_geometry::verify_warp(left.samples[5].detail,warped_detail,singular).verified,"Degenerate warp rejected");
        // Unit-rate evidence on both sides forbids an artificial hard-cut warp.
        media::EditReview cut_oracle;
        std::vector<media::edit_detail::Anchor> cut_anchors;
        for(unsigned j=0;j<4;++j)cut_anchors.push_back({j,j,media::EditSpatial::full,1.});
        for(unsigned j=4;j<8;++j)cut_anchors.push_back({40+j,j,media::EditSpatial::full,1.});
        media::edit_detail::optimize(left,left,cut_anchors,cut_oracle,100000,{});
        require(cut_oracle.segments.size()==2,"Hard cut versus sustained rate");
        require(edit.geometry_skipped_full_coverage&&std::all_of(edit.segments.begin(),edit.segments.end(),
            [](const auto& segment){return segment.spatial==media::EditSpatial::full;}),"Whole-frame evidence precedence");
        const auto rotation=media::review_edits(left,rotated);
        require(!rotation.incomplete&&rotation.target_verified_coverage==1.&&rotation.segments.size()==1&&
            rotation.segments[0].spatial==media::EditSpatial::rotate90,"Joint spatial and temporal rotation");
        // Weighted interval optimum beats longest-first greedy selection.
        std::vector<media::edit_detail::Candidate> candidates{
            {{0,5,3,8,6,1.,1.,media::EditSpatial::full,false},0},
            {{0,4,0,4,5,1.,1.,media::EditSpatial::full,false},1},
            {{0,4,5,9,5,1.,1.,media::EditSpatial::full,false},2}};
        require(media::edit_detail::select(candidates).size()==2,"Exact candidate interval optimum");
        media::TemporalAnalyzer temporal;
        auto tframe=left.samples.front();
        tframe.pixel_quality=media::PixelQuality{};
        for(unsigned i=0;i<5;++i){
            tframe.actual_milliseconds=i*1000;
            const auto level=i==1?.6:.3;
            tframe.detail.luma.fill(static_cast<float>(level));
            tframe.pixel_quality->mean_luma=level;
            temporal.append(tframe);
        }
        const auto td=temporal.finish();
        require(td.samples==5&&td.transitions==4&&td.flash_candidates==1&&td.near_repeats==2&&
            td.repeat_runs==1&&td.longest_repeat_run==2,"Temporal sample evidence");
        reject([&]{temporal.append(tframe);});
        const auto ns=media::natural_statistics(tframe.detail);
        require(ns.values[0]<1e-12&&ns.values[3]<1e-12,"Flat natural statistics");
        const auto rich=media::natural_statistics(left.samples.front().detail);
        require(rich.values[0]>.01&&rich.values[3]>.01&&std::all_of(rich.values.begin(),rich.values.end(),
            [](double v){return std::isfinite(v)&&v>=0&&v<=1;}),"Multiscale natural statistics");
        tframe.detail.luma[0]=-1;
        reject([&]{static_cast<void>(media::natural_statistics(tframe.detail));});
        const auto fixed=media::review_video(left,many);
        require(!fixed.search_incomplete&&fixed.segments.size()==8&&std::abs(fixed.right_coverage-1)<1e-9,"Fixed multi-edit search");
        require(std::abs(fixed.left_verified_coverage-.48)<1e-9&&fixed.right_verified_coverage==1.,
            "Fixed verified coverage is not interval coverage");
        const auto fixed_budget=media::review_video(left,many,.97,{},1);
        require(fixed_budget.search_incomplete&&fixed_budget.segments.empty(),"Fixed work budget");
        media::VideoObservation large;large.period_ms=1000;
        for(unsigned i=0;i<2600;++i){
            media::VideoSample frame;frame.frame.milliseconds=i*1000ull;frame.actual_milliseconds=i*1000;
            frame.frame.grid.width=64;frame.frame.grid.height=64;
            for(auto& v:frame.frame.grid.values){rng=rng*1664525u+1013904223u;v=static_cast<float>(rng%1000)/1000.f;}
            for(auto& v:frame.detail.luma){rng=rng*1664525u+1013904223u;v=static_cast<float>(rng%1000)/1000.f;}
            frame.has_detail=true;large.samples.push_back(frame);
        }
        media::VideoObservation extreme;extreme.period_ms=250;
        for(const auto index:{1000u,1128u,1328u,1584u,1840u}){
            auto sample=large.samples[index];const auto t=static_cast<unsigned>(extreme.samples.size())*extreme.period_ms;
            sample.frame.milliseconds=t;sample.actual_milliseconds=t;extreme.samples.push_back(sample);
        }
        const auto extreme_result=media::review_variable_speed(large,extreme);
        require(!extreme_result.band_limited&&extreme_result.review.segments.size()==1&&
            extreme_result.review.segments.front().left_first==1000&&extreme_result.review.right_verified_coverage==1.&&
            extreme_result.review.right_period()==250&&extreme_result.review.segments.front().speed_ratio==840.,
            "Extreme rate and independent clocks");
        media::VideoObservation excerpt;excerpt.period_ms=1000;
        for(unsigned j=2300;j<2310;++j){
            auto sample=large.samples[j];const auto t=static_cast<unsigned>(excerpt.samples.size())*excerpt.period_ms;
            sample.frame.milliseconds=t;sample.actual_milliseconds=t;excerpt.samples.push_back(sample);
        }
        const auto late=media::review_long_video(large,excerpt);
        require(std::abs(late.review.left_verified_coverage-10./2600)<1e-12&&
            late.review.right_verified_coverage==1.,"Long verified coverage");
        require(!late.review.segments.empty()&&late.review.segments.front().left_first==2300&&late.review.right_coverage==1.,
            "Bidirectional retrieval of late short excerpt");
        for(auto& frame:right.samples)for(auto& v:frame.detail.luma)v=1-v;
        require(media::review_variable_speed(left,right).review.segments.empty(),"Variable detail rejection");
        std::cout<<"P1 P010, HDR transfer, spectral audio, image quality and variable speed regressions passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
