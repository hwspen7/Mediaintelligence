#include "video_processing/video_intelligence.hpp"
#include "system_security/private_workspace.hpp"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace {
void require(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
struct Workspace{
    std::filesystem::path path;
    Workspace(){path=media::create_private_workspace(std::filesystem::temp_directory_path()/
        ("media-native-video-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));}
    ~Workspace(){std::error_code e;std::filesystem::remove_all(path,e);}
};
}
int wmain(int argc,wchar_t** argv){
    try{
        require(argc==3||argc==4,"Usage: video-runtime-tests <worker> <fixture> [strict]");
        const std::filesystem::path worker=argv[1],source=argv[2];
        const auto fp=media::fingerprint(worker),before=media::fingerprint(source);
        const media::ArtifactExpectation artifact{fp.identity.size,fp.sha256};
        require(before.sha256=="7f940a63b6fcf81d2ce2c221780e6d25d8a9d7d8b69aa85a6692c080584dcf67",
            "Unexpected video fixture digest");
        Workspace workspace;
        media::WorkerLimits limits{256*1024*1024,30000,argc==4?
            media::WorkerIsolation::app_container:media::WorkerIsolation::restricted_token};
        const auto dense=media::observe_video(worker,artifact,workspace.path,source,1000,limits);
        const auto coarse=media::observe_video(worker,artifact,workspace.path,source,5000,limits);
        require(dense.samples.size()==6&&coarse.samples.size()==2,"Sample coverage");
        constexpr std::array<std::array<int,3>,6> expected{{{220,30,30},{30,220,30},{30,30,220},
            {210,210,30},{210,30,210},{30,210,210}}};
        for(std::size_t i=0;i<dense.samples.size();++i){
            const auto& sample=dense.samples[i];
            require(sample.frame.milliseconds==i*1000&&sample.actual_milliseconds==i*1000,"Sample timestamp");
            require(sample.frame.grid.width==64&&sample.frame.grid.height==48,"Decoded geometry");
            require(sample.has_detail,"Missing independently sampled fine video structure");
            const auto y=(77.*expected[i][0]+150.*expected[i][1]+29.*expected[i][2])/256.;
            for(const auto value:sample.detail.luma)
                require(std::abs(static_cast<double>(value)*255-y)<=20,"Independent luminance color oracle");
            for(unsigned c=0;c<media::visual_dimensions;++c)
                require(std::abs(static_cast<double>(sample.frame.grid.values[c])*255-expected[i][c%3])<=20,
                    "Independent RGB color oracle mismatch");
        }
        require(media::compare_grids(dense.samples[0].frame.grid,coarse.samples[0].frame.grid)==1&&
            media::compare_grids(dense.samples[5].frame.grid,coarse.samples[1].frame.grid)==1,"Coarse/dense mismatch");
        const auto p0=media::observe_video_page(worker,artifact,workspace.path,source,1000,0,2,limits);
        const auto p1=media::observe_video_page(worker,artifact,workspace.path,source,1000,2,2,limits);
        const auto p2=media::observe_video_page(worker,artifact,workspace.path,source,1000,4,2,limits);
        require(p0.more&&p1.more&&!p2.more,"Paged exact end boundary");
        std::size_t ordinal{};
        for(const auto* page:{&p0,&p1,&p2})for(const auto& sample:page->samples){
            require(sample.frame.milliseconds==dense.samples[ordinal].frame.milliseconds&&
                sample.rgb_detail==dense.samples[ordinal].rgb_detail,"Page parity");++ordinal;
        }
        require(ordinal==6,"Complete page coverage");
        const auto continuous=media::observe_video_paged(worker,artifact,workspace.path,source,1000,6,limits);
        require(continuous.samples.size()==6,"Continuous complete timeline");
        for(std::size_t i=0;i<6;++i)require(continuous.samples[i].rgb_detail==dense.samples[i].rgb_detail&&
            continuous.samples[i].actual_milliseconds==dense.samples[i].actual_milliseconds,"Continuous parity");
        bool truncated=false;
        try{static_cast<void>(media::observe_video_paged(worker,artifact,workspace.path,source,1000,2,limits));}
        catch(const std::exception&){truncated=true;}
        require(truncated,"Continuous budget fails closed");
        std::size_t seen{},pages{};
        const auto streamed=media::stream_video_pages(worker,artifact,workspace.path,source,1000,6,2,
            [&](std::span<const media::VideoSample> page){
                require(page.size()==2,"Continuous page capacity");
                for(const auto& sample:page){require(sample.rgb_detail==dense.samples[seen].rgb_detail,"Visitor page parity");++seen;}
                ++pages;
            },limits);
        require(streamed.samples==6&&streamed.pages==3&&seen==6&&pages==3,"Single-session actual page coverage");
        bool aborted=false;
        try{static_cast<void>(media::stream_video_pages(worker,artifact,workspace.path,source,1000,6,2,
            [](std::span<const media::VideoSample>){throw std::runtime_error("Fixture visitor abort");},limits));}
        catch(const std::exception&){aborted=true;}
        require(aborted,"Visitor failure must abort worker");
        const auto quality=media::stream_video_pages(worker,artifact,workspace.path,source,1000,6,2,
            [](std::span<const media::VideoSample> page){for(const auto& frame:page)require(frame.pixel_quality.has_value()&&
                frame.pixel_quality->pixels==64*48,"Native full-pixel quality evidence");},limits,{},true);
        require(quality.pages==3&&quality.samples==6,"Quality stream coverage");
        const auto geometric=media::observe_video_paged(worker,artifact,workspace.path,source,1000,6,limits,{},true);
        require(geometric.samples.size()==dense.samples.size(),"Geometry stream sample coverage");
        for(std::size_t i=0;i<geometric.samples.size();++i)
            require(geometric.samples[i].geometry.has_value()&&geometric.samples[i].rgb_detail==dense.samples[i].rgb_detail&&
                geometric.samples[i].geometry->points.size()<=media::video_geometry_point_limit,"Geometry stream parity");
        std::size_t all_count{};
        const auto all_frames=media::stream_video_pages(worker,artifact,workspace.path,source,media::video_all_frames_period,
            media::video_timeline_limit,2,[&](std::span<const media::VideoSample> page){
                for(const auto& frame:page){
                    require(frame.pixel_quality.has_value()&&frame.quality_pyramid.has_value()&&frame.actual_milliseconds==frame.frame.milliseconds,
                        "All-frame native quality and timestamp");
                    ++all_count;
                }
            },limits,{},true);
        require(all_count==all_frames.samples&&all_count>=dense.samples.size(),"Complete native frame coverage");
        const auto repeat=media::observe_video(worker,artifact,workspace.path,source,1000,limits);
        require(media::compare_video(dense,repeat,.99,6).alignment.frames==6,"Repeated video mismatch");
        const auto bad=workspace.path/"malformed.mp4";
        {std::ofstream out(bad,std::ios::binary);out<<"not a video payload";}
        bool rejected=false;
        try{static_cast<void>(media::observe_video(worker,artifact,workspace.path,bad,1000,limits));}
        catch(const std::exception&){rejected=true;}
        require(rejected,"Malformed video accepted");
        const auto recovered=media::observe_video(worker,artifact,workspace.path,source,1000,limits);
        require(media::compare_video(dense,recovered,.99,6).alignment.frames==6,
            "Video worker failed to recover after malformed source");
        require(media::fingerprint(source).sha256==before.sha256,"Media was modified");
        std::cout<<"Native H.264 RGB/timestamp oracle: 6 dense + 2 coarse samples, repeat and malformed checks passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
