#include "video_processing/video_intelligence.hpp"
#include "system_security/private_workspace.hpp"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string_view>
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
using Bytes=std::vector<unsigned char>;
void fourcc(Bytes& out,std::string_view text){require(text.size()==4,"Invalid fixture tag");out.insert(out.end(),text.begin(),text.end());}
void u32(Bytes& out,std::uint32_t value){for(unsigned i=0;i<4;++i)out.push_back(static_cast<unsigned char>(value>>(8*i)));}
void u16(Bytes& out,unsigned value){out.push_back(static_cast<unsigned char>(value));out.push_back(static_cast<unsigned char>(value>>8));}
void append(Bytes& out,const Bytes& data){out.insert(out.end(),data.begin(),data.end());}
Bytes chunk(std::string_view tag,const Bytes& data){Bytes out;fourcc(out,tag);u32(out,static_cast<std::uint32_t>(data.size()));append(out,data);if(data.size()%2)out.push_back(0);return out;}
Bytes list(std::string_view tag,const Bytes& data){Bytes out;fourcc(out,tag);append(out,data);return chunk("LIST",out);}
constexpr unsigned width=64,height=48,frame_bytes=width*height*3;
constexpr std::array<std::array<unsigned,3>,3> colors{{{40,120,200},{200,40,120},{120,200,40}}};
Bytes avi(){
    Bytes avih;for(const auto n:std::array<std::uint32_t,14>{1000000,frame_bytes,0,0,3,0,1,frame_bytes,width,height,0,0,0,0})u32(avih,n);
    Bytes strh;fourcc(strh,"vids");fourcc(strh,"DIB ");u32(strh,0);u16(strh,0);u16(strh,0);
    for(const auto n:std::array<std::uint32_t,8>{0,1,1,0,3,frame_bytes,0xffffffffu,0})u32(strh,n);
    for(const auto n:{0u,0u,width,height})u16(strh,n);
    Bytes strf;u32(strf,40);u32(strf,width);u32(strf,height);u16(strf,1);u16(strf,24);
    for(const auto n:{0u,frame_bytes,0u,0u,0u,0u})u32(strf,n);
    Bytes strl=chunk("strh",strh);append(strl,chunk("strf",strf));
    Bytes hdrl=chunk("avih",avih);append(hdrl,list("strl",strl));
    Bytes movi;
    for(const auto& color:colors){
        Bytes data;data.reserve(frame_bytes);
        for(unsigned i=0;i<width*height;++i)for(int c=2;c>=0;--c)data.push_back(static_cast<unsigned char>(color[static_cast<std::size_t>(c)]));
        append(movi,chunk("00db",data));
    }
    Bytes riff;fourcc(riff,"AVI ");append(riff,list("hdrl",hdrl));append(riff,list("movi",movi));return chunk("RIFF",riff);
}
struct Workspace{
    std::filesystem::path path=media::create_private_workspace(std::filesystem::temp_directory_path()/
        ("media-extended-video-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
    ~Workspace(){std::error_code error;std::filesystem::remove_all(path,error);}
};
}
int wmain(int argc,wchar_t** argv){
    try{
        require(argc==2,"Missing extended worker");
        Workspace workspace;
        const std::filesystem::path worker=argv[1],source=workspace.path/"reference.avi";
        const auto encoded=avi();
        {std::ofstream file(source,std::ios::binary);file.write(reinterpret_cast<const char*>(encoded.data()),static_cast<std::streamsize>(encoded.size()));file.close();require(static_cast<bool>(file),"Write AVI");}
        const auto fp=media::fingerprint(worker),before=media::fingerprint(source);
        const media::ArtifactExpectation artifact{fp.identity.size,fp.sha256};
        const media::WorkerLimits limits{256*1024*1024,30000,media::WorkerIsolation::app_container};
        const auto check=[](const media::VideoSample& sample,std::size_t index){
            require(index<colors.size()&&sample.frame.milliseconds==index*1000&&sample.actual_milliseconds==index*1000,"AVI timeline oracle");
            require(sample.frame.grid.width==width&&sample.frame.grid.height==height&&sample.has_detail,"AVI geometry oracle");
            for(std::size_t k=0;k<sample.rgb_detail.size();++k)
                require(std::to_integer<unsigned>(sample.rgb_detail[k])==colors[index][k%3],"AVI exact color oracle");
        };
        const auto dense=media::observe_video(worker,artifact,workspace.path,source,1000,limits);
        require(dense.samples.size()==colors.size(),"AVI sample count");
        for(std::size_t i=0;i<dense.samples.size();++i)check(dense.samples[i],i);
        const auto first=media::observe_video_page(worker,artifact,workspace.path,source,1000,0,2,limits);
        const auto last=media::observe_video_page(worker,artifact,workspace.path,source,1000,2,2,limits);
        require(first.more&&!last.more&&first.samples.size()==2&&last.samples.size()==1,"AVI page boundary");
        check(first.samples[0],0);check(first.samples[1],1);check(last.samples[0],2);
        std::size_t count{};
        const auto result=media::stream_video_pages(worker,artifact,workspace.path,source,0,3,2,
            [&](std::span<const media::VideoSample> samples){
                for(const auto& frame:samples){
                    check(frame,count++);
                    require(frame.pixel_quality.has_value()&&frame.pixel_quality->pixels==width*height&&frame.quality_pyramid.has_value(),"AVI full-pixel quality");
                }
            },limits,{},true);
        require(count==3&&result.samples==3&&result.pages==2,"AVI complete stream");
        require(media::fingerprint(source).sha256==before.sha256,"AVI source modified");
        std::cout<<"Extended AVI pixel, timeline, page and full-quality oracles passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
