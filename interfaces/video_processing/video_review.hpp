#pragma once
#include "video_processing/video_intelligence.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace media {
enum class VideoSpatialMode { full, left_center_crop, right_center_crop, interior };
struct VideoReviewSegment {
    std::size_t left_first{},left_last{},right_first{},right_last{},matched{};
    double mean_similarity{},speed_ratio{};
    VideoSpatialMode mode{};
};
struct VideoReview {
    unsigned period_ms{};
    std::vector<VideoReviewSegment> segments;
    double left_coverage{},right_coverage{};
    unsigned right_period_ms{}; // zero means the common legacy sampling period
    double left_verified_coverage{},right_verified_coverage{};
    std::size_t search_work{};
    bool search_incomplete{};
    [[nodiscard]] unsigned right_period()const noexcept{return right_period_ms?right_period_ms:period_ms;}
};
namespace review_detail {
inline double spatial_score(const VisualGrid& a,const VisualGrid& b,VideoSpatialMode mode){
    if(mode==VideoSpatialMode::full)return compare_grids(a,b);
    const auto ratio=static_cast<double>(a.width)*b.height/(static_cast<double>(a.height)*b.width);
    if(ratio<.8||ratio>1.25)return 0;
    double error{};unsigned n{};
    if(mode==VideoSpatialMode::left_center_crop||mode==VideoSpatialMode::right_center_crop){
        // Compare the exact central 4x4 area bins to 2x2 pooled bins of
        // the crop, rather than inventing unavailable sub-grid detail.
        const auto& original=mode==VideoSpatialMode::left_center_crop?a:b;
        const auto& cropped=mode==VideoSpatialMode::left_center_crop?b:a;
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)for(unsigned c=0;c<3;++c){
            double pooled{};
            for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx)
                pooled+=cropped.values[((2*y+dy)*8+2*x+dx)*3+c];
            const auto d=original.values[((y+2)*8+x+2)*3+c]-pooled/4;
            error+=d*d;++n;
        }
    }else{
        for(unsigned y=1;y<7;++y)for(unsigned x=1;x<7;++x)for(unsigned c=0;c<3;++c){
            const auto d=static_cast<double>(a.values[(y*8+x)*3+c])-b.values[(y*8+x)*3+c];
            error+=d*d;++n;
        }
    }
    const auto score=1-std::sqrt(error/n);
    // An interior-only hypothesis is deliberately not a universal watermark detector.
    if(mode==VideoSpatialMode::interior&&compare_grids(a,b)<.75)return 0;
    return std::clamp(score,0.,1.);
}
inline void validate(const VideoObservation& v){
    if(!video_period_supported(v.period_ms)||v.samples.empty()||v.samples.size()>video_timeline_limit)
        throw std::invalid_argument("Invalid review timeline");
    std::uint32_t last{};
    for(std::size_t i=0;i<v.samples.size();++i){
        const auto& s=v.samples[i];
        if(s.frame.milliseconds!=i*static_cast<std::uint64_t>(v.period_ms)||
           s.actual_milliseconds<s.frame.milliseconds||
           s.actual_milliseconds-s.frame.milliseconds>v.period_ms/2||(i&&s.actual_milliseconds<=last))
            throw std::invalid_argument("Invalid review timestamp");
        static_cast<void>(compare_grids(s.frame.grid,s.frame.grid));
        last=s.actual_milliseconds;
    }
}
inline bool textured(const VisualGrid& g){
    double sum{},square{};
    for(unsigned c=0;c<3;++c){
        double a{},b{};
        for(unsigned i=c;i<visual_dimensions;i+=3){a+=g.values[i];b+=g.values[i]*g.values[i];}
        sum+=b/64;square+=(a/64)*(a/64);
    }
    return sum-square>.0075;
}
struct Cell {
    unsigned count{},left_start{},right_start{};
    double sum{};
};
inline bool better(const Cell& a,const Cell& b){
    return a.count>b.count||(a.count==b.count&&a.sum>b.sum);
}
}
// Bounded, local alignment: monotone 1:1, 1:2 and 2:1 transitions,
// fixed spatial hypothesis per segment, disjoint intervals on both clips.
// Candidate evidence only; not a duplicate/deletion verdict.
inline VideoReview review_video(const VideoObservation& left,const VideoObservation& right,
    double threshold=.97,std::stop_token stop={},std::size_t work_budget=16777216){
    using namespace review_detail;
    if(!std::isfinite(threshold)||threshold<.9||threshold>1||left.period_ms!=right.period_ms)
        throw std::invalid_argument("Invalid video review policy");
    validate(left);validate(right);
    const auto n=left.samples.size(),m=right.samples.size();
    if(n*m>262144)throw std::invalid_argument("Video review pair budget exceeded");
    VideoReview result{left.period_ms,{},0,0};
    const auto pass_work=4*n*m;
    std::size_t verified_matches{};
    if(work_budget>67108864)throw std::invalid_argument("Invalid fixed alignment budget");
    if(pass_work>work_budget){result.search_incomplete=true;return result;}
    result.search_work=pass_work;
    const bool short_clip=left.period_ms==250&&std::min(n,m)<16;
    const unsigned minimum=left.period_ms==250?4u:3u;
    const std::array modes{VideoSpatialMode::full,VideoSpatialMode::left_center_crop,
        VideoSpatialMode::right_center_crop,VideoSpatialMode::interior};
    std::array<std::vector<float>,4> scores;
    for(std::size_t k=0;k<modes.size();++k){
        auto& table=scores[k];table.resize(n*m);
        for(std::size_t i=0;i<n;++i){
            if(stop.stop_requested())throw Cancelled{};
            for(std::size_t j=0;j<m;++j)
                table[i*m+j]=static_cast<float>(spatial_score(left.samples[i].frame.grid,right.samples[j].frame.grid,modes[k]));
        }
    }
    std::vector<bool> used_left(n),used_right(m);
    std::size_t remaining_left=n,remaining_right=m;
    std::vector<Cell> cells(n*m);
    while(std::min(remaining_left,remaining_right)>=minimum){
        if(pass_work>work_budget-result.search_work){result.search_incomplete=true;break;}
        result.search_work+=pass_work;
        Cell best{};std::size_t bi{},bj{},bk{};
        for(std::size_t k=0;k<modes.size();++k){
            std::fill(cells.begin(),cells.end(),Cell{});
            for(std::size_t i=0;i<n;++i){
                if(stop.stop_requested())throw Cancelled{};
                for(std::size_t j=0;j<m;++j){
                    const auto score=static_cast<double>(scores[k][i*m+j]);
                    if(used_left[i]||used_right[j]||score<threshold)continue;
                    Cell cell{1,static_cast<unsigned>(i),static_cast<unsigned>(j),score};
                    for(const auto& step:std::array<std::array<unsigned,2>,3>{{{1,1},{1,2},{2,1}}}){
                        const auto di=step[0],dj=step[1];
                        if(i<di||j<dj||(di==2&&used_left[i-1])||(dj==2&&used_right[j-1]))continue;
                        auto candidate=cells[(i-di)*m+j-dj];
                        if(!candidate.count)continue;
                        ++candidate.count;candidate.sum+=score;
                        if(better(candidate,cell))cell=candidate;
                    }
                    cells[i*m+j]=cell;
                    if(cell.count<minimum||!better(cell,best))continue;
                    if(short_clip){
                        const auto span_left=i-cell.left_start+1,span_right=j-cell.right_start+1;
                        // Demand coverage of the shorter short clip and actual
                        // temporal/spatial evidence, not repeated flat frames.
                        if((n<=m?span_left*4<n*3:span_right*4<m*3))continue;
                        bool varied=false,texture=false;
                        const auto& first=left.samples[cell.left_start].frame.grid;
                        for(std::size_t p=cell.left_start;p<=i;++p){
                            const auto& g=left.samples[p].frame.grid;
                            texture=texture||textured(g);varied=varied||compare_grids(first,g)<.995;
                        }
                        if(!varied||!texture)continue;
                    }
                    best=cell;bi=i;bj=j;bk=k;
                }
            }
        }
        if(!best.count)break;
        const auto a=static_cast<std::size_t>(best.left_start),b=static_cast<std::size_t>(best.right_start);
        result.segments.push_back({a,bi,b,bj,best.count,best.sum/best.count,
            static_cast<double>(bi-a)/static_cast<double>(bj-b),modes[bk]});
        for(auto i=a;i<=bi;++i)used_left[i]=true;
        for(auto j=b;j<=bj;++j)used_right[j]=true;
        remaining_left-=bi-a+1;remaining_right-=bj-b+1;
        result.left_coverage+=static_cast<double>(bi-a+1)/static_cast<double>(n);
        result.right_coverage+=static_cast<double>(bj-b+1)/static_cast<double>(m);
        verified_matches+=best.count;
    }
    result.left_verified_coverage=static_cast<double>(verified_matches)/static_cast<double>(n);
    result.right_verified_coverage=static_cast<double>(verified_matches)/static_cast<double>(m);
    return result;
}
}
