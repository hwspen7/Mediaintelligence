#include "media/video_intelligence.hpp"
#include "media/video_sampling_clock.hpp"
#include "media/video_geometry.hpp"
#include "media/binary_protocol.hpp"
#include <iostream>
#include <stdexcept>
namespace {
void require(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
template<class F>void reject(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("Invalid video accepted");}
}
int main(){
    try{
        const auto native_geometry=media::video_geometry(160,120);
        const auto padded=media::video_output_geometry(160,128,{},native_geometry);
        require(padded.visible==media::VideoRect{0,0,160,120},"H264 padded surface");
        const auto explicit_crop=media::video_output_geometry(176,128,media::VideoRect{8,4,160,120},native_geometry);
        require(explicit_crop.visible==media::VideoRect{8,4,160,120},"Explicit display aperture");
        const auto coded=media::video_geometry(160,128,media::VideoRect{0,0,160,120});
        require(media::video_output_geometry(160,120,{},coded).visible==native_geometry.visible,"Already cropped output");
        reject([&]{static_cast<void>(media::video_geometry(160,128,media::VideoRect{0,9,160,120}));});
        reject([&]{static_cast<void>(media::video_output_geometry(160,144,{},native_geometry));});
        reject([&]{static_cast<void>(media::video_geometry(8192,8192));});
        media::VideoGeometryGuard guard;
        guard.observe(native_geometry);guard.observe(padded);guard.observe(explicit_crop);
        reject([&]{guard.observe(media::video_geometry(320,240));});
        // Exercise the actual sampling clock on 120 frames at 10 fps,
        // with a 200 ms composition offset and an exclusive end boundary.
        for(const unsigned period:{1000u,5000u}){
            for(const std::int64_t origin:{0ll,2000000ll}){
                for(const std::uint64_t duration:{0ull,120000000ull}){
                    media::VideoSamplingClock clock(period,2048,duration);
                    for(int i=0;i<120;++i){
                        const auto point=clock.observe(origin+static_cast<std::int64_t>(i)*1000000);
                        if(point)require(point->nominal_ms==point->actual_ms,"Relative sampling timestamp");
                    }
                    require(clock.count()==(period==1000?12u:3u),"Offset sampling count");
                    if(duration)require(!clock.observe(origin+120000000),"Exclusive end sampled");
                }
            }
        }
        media::VideoSamplingClock short_clock(1000,2048,20000000);
        for(int i=0;i<20;++i)static_cast<void>(short_clock.observe(2000000+i*1000000ll));
        require(short_clock.count()==2&&!short_clock.observe(22000000),"Short clip endpoint");
        media::VideoSamplingClock invalid_clock(1000,2048);
        static_cast<void>(invalid_clock.observe(2000000));
        reject([&]{static_cast<void>(invalid_clock.observe(1000000));});
        reject([&]{static_cast<void>(invalid_clock.observe(18000000));});
        media::VideoSamplingClock bounded_clock(1000,1);
        static_cast<void>(bounded_clock.observe(0));
        reject([&]{static_cast<void>(bounded_clock.observe(10000000));});
        std::vector<std::byte> bytes(4+3*media::video_sample_wire_bytes);
        media::wire_write(bytes,0,3);
        for(unsigned i=0;i<3;++i){
            auto item=std::span(bytes).subspan(4+i*media::video_sample_wire_bytes,media::video_sample_wire_bytes);
            media::wire_write(item,0,i*1000);media::wire_write(item,4,i*1000+20);
            media::wire_write(item,8,1920);media::wire_write(item,12,1080);
            for(unsigned c=0;c<media::visual_dimensions;++c)item[16+c]=static_cast<std::byte>(i*100);
        }
        auto samples=media::parse_video_samples(bytes,1000);
        require(samples.size()==3&&samples[2].actual_milliseconds==2020,"Sample parse");
        media::VideoObservation a{{},1000,samples},b=a;
        auto match=media::compare_video(a,b,.99,3);
        require(match.alignment.frames==3&&match.left_coverage==1&&match.right_coverage==1,"Video self match");
        auto single=a;single.samples.resize(1);
        const auto short_match=media::compare_video(single,a,.99,1);
        require(short_match.alignment.frames==1&&short_match.left_coverage==1&&short_match.right_coverage>0.33&&short_match.right_coverage<0.34,"Singleton comparison");
        require(media::compare_video(single,a,.99,3).alignment.frames==0,"Singleton is not a three-frame match");
        const auto reverse=media::compare_video(a,single,.99,1);
        require(reverse.alignment.frames==1&&reverse.right_coverage==1,"Reverse singleton comparison");
        auto bad=bytes;media::wire_write(bad,8,501);
        reject([&]{static_cast<void>(media::parse_video_samples(bad,1000));});
        reject([&]{static_cast<void>(media::parse_video_samples(std::span(bytes).first(bytes.size()-1),1000));});
        reject([&]{static_cast<void>(media::parse_video_samples(bytes,2000));});
        b.samples[1].actual_milliseconds=999;
        reject([&]{static_cast<void>(media::compare_video(a,b,.99,1));});
        std::cout<<"Video wire and timeline tests passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
