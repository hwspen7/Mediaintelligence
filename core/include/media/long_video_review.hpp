#pragma once
#include "media/video_candidates.hpp"
#include "media/video_detail_review.hpp"
#include <map>
namespace media {
struct LongVideoReview {
    VideoReview review;
    VideoDetailEvidence fine;
    std::size_t anchor_checks{},frame_checks{};
};
// Bounded same-speed, shifted-interval search for already decoded long
// timelines. Offset hypotheses are voted by anchors; verify in streaming
// order with constant auxiliary memory per hypothesis. No seek or decode
// extension and no arbitrary-speed claim.
inline LongVideoReview review_long_video(const VideoObservation& a,const VideoObservation& b,
    std::stop_token stop={}){
    review_detail::validate(a);review_detail::validate(b);
    if(a.period_ms!=b.period_ms)throw std::invalid_argument("Incompatible long timeline periods");
    LongVideoReview out;out.review.period_ms=a.period_ms;
    const auto n=a.samples.size(),m=b.samples.size();
    std::map<int,unsigned> votes;
    for(auto i:select_video_anchors(a,16)){
        if(stop.stop_requested())throw Cancelled{};
        if(!review_detail::textured(a.samples[i].frame.grid))continue;
        for(std::size_t j=0;j<m;++j){
            ++out.anchor_checks;
            if(compare_grids(a.samples[i].frame.grid,b.samples[j].frame.grid)>=.97)
                ++votes[static_cast<int>(j)-static_cast<int>(i)];
        }
    }
    std::vector<std::pair<int,unsigned>> offsets(votes.begin(),votes.end());
    std::sort(offsets.begin(),offsets.end(),[](const auto& l,const auto& r){
        if(l.second!=r.second)return l.second>r.second;
        if(std::abs(l.first)!=std::abs(r.first))return std::abs(l.first)<std::abs(r.first);
        return l.first<r.first;
    });
    if(offsets.size()>8)offsets.resize(8);
    std::size_t best{};
    for(const auto& [offset,vote]:offsets){
        if(stop.stop_requested())throw Cancelled{};
        if(vote<2)continue;
        const auto start_a=static_cast<std::size_t>(std::max(0,-offset));
        const auto start_b=static_cast<std::size_t>(std::max(0,offset));
        if(start_a>=n||start_b>=m)continue;
        const auto count=std::min(n-start_a,m-start_b);
        std::size_t run{},texture{},begin{};
        double sum{},luma{},gradient{};
        for(std::size_t k=0;k<count;++k){
            if(stop.stop_requested())throw Cancelled{};
            ++out.frame_checks;
            const auto& x=a.samples[start_a+k];const auto& y=b.samples[start_b+k];
            const auto coarse=compare_grids(x.frame.grid,y.frame.grid);
            DetailEvidence detail;
            if(coarse>=.97&&x.has_detail&&y.has_detail)detail=compare_detail(x.detail,y.detail,0);
            if(detail.luma_similarity<.94||(detail.informative&&detail.gradient_cosine<.85)){
                run=texture=0;sum=luma=gradient=0;continue;
            }
            if(!run)begin=k;
            ++run;sum+=coarse;luma+=detail.luma_similarity;
            if(detail.informative){++texture;gradient+=detail.gradient_cosine;}
            if(run<3||texture<3||run<=best)continue;
            best=run;
            out.review.segments={{start_a+begin,start_a+k,start_b+begin,start_b+k,run,
                sum/static_cast<double>(run),1.,VideoSpatialMode::full}};
            out.review.left_coverage=static_cast<double>(run)/static_cast<double>(n);
            out.review.right_coverage=static_cast<double>(run)/static_cast<double>(m);
            out.fine={run,texture,0,1.,luma/static_cast<double>(run),gradient/static_cast<double>(texture),true};
        }
    }
    out.fine.checked_cells=out.frame_checks;
    return out;
}
}
