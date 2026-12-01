#include "media/video_intelligence.hpp"
#include "media/binary_protocol.hpp"
#include <iostream>
#include <stdexcept>
namespace {
void require(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
template<class F>void reject(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("Invalid video accepted");}
}
int main(){
    try{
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
