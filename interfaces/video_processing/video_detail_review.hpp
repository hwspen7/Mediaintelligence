#pragma once
#include "video_processing/video_review.hpp"
namespace media {
struct VideoDetailEvidence {
    std::size_t matched{},textured_matches{},checked_cells{};
    double coverage{},mean_luma{},mean_gradient{};
    bool verified{};
};
// Independently reverify a proposed FULL spatial segment with actual 32x32
// decoded luminance. Monotone 1:1, 1:2, 2:1 transitions inside a narrow band
// around the segment's endpoint-derived timing map. No fine evidence from
// an upscaled 8x8 grid is accepted.
inline VideoDetailEvidence verify_video_detail(const VideoObservation& a,const VideoObservation& b,
    const VideoReviewSegment& segment,std::stop_token stop={}){
    review_detail::validate(a);review_detail::validate(b);
    VideoDetailEvidence out;
    if(a.period_ms!=b.period_ms||segment.mode!=VideoSpatialMode::full||
        segment.left_first>=segment.left_last||segment.right_first>=segment.right_last||
        segment.left_last>=a.samples.size()||segment.right_last>=b.samples.size())return out;
    const auto n=segment.left_last-segment.left_first+1,m=segment.right_last-segment.right_first+1;
    if(n*m>262144)return out;
    struct Cell {unsigned count{},textured{};double luma{},gradient{};};
    std::vector<Cell> dp(n*m);
    for(std::size_t i=0;i<n;++i){
        if(stop.stop_requested())throw Cancelled{};
        const auto center=i*(m-1)/(n-1);
        const auto begin=center>4?center-4:0;
        const auto end=std::min(m-1,center+4);
        for(auto j=begin;j<=end;++j){
            ++out.checked_cells;
            const auto& l=a.samples[segment.left_first+i];
            const auto& r=b.samples[segment.right_first+j];
            if(!l.has_detail||!r.has_detail||compare_grids(l.frame.grid,r.frame.grid)<.97)continue;
            const auto detail=compare_detail(l.detail,r.detail,0);
            if(detail.luma_similarity<.94||(detail.informative&&detail.gradient_cosine<.85))continue;
            Cell cell{};
            if(i==0&&j==0)cell.count=1;
            for(const auto& step:std::array<std::array<unsigned,2>,3>{{{1,1},{1,2},{2,1}}}){
                const auto di=step[0],dj=step[1];
                if(i<di||j<dj)continue;
                auto candidate=dp[(i-di)*m+j-dj];
                if(!candidate.count)continue;
                ++candidate.count;
                if(candidate.count>cell.count||(candidate.count==cell.count&&candidate.textured>cell.textured))
                    cell=candidate;
            }
            if(!cell.count)continue;
            cell.luma+=detail.luma_similarity;
            if(detail.informative){++cell.textured;cell.gradient+=detail.gradient_cosine;}
            dp[i*m+j]=cell;
        }
    }
    const auto& last=dp.back();
    out.matched=last.count;out.textured_matches=last.textured;
    out.coverage=static_cast<double>(last.count)/static_cast<double>(std::min(n,m));
    if(last.count)out.mean_luma=last.luma/last.count;
    if(last.textured)out.mean_gradient=last.gradient/last.textured;
    out.verified=out.coverage>=.90&&last.textured>=3&&out.mean_luma>=.94&&out.mean_gradient>=.85;
    return out;
}
}
