#pragma once
#include "video_processing/video_candidates.hpp"
#include "video_processing/video_detail_review.hpp"
#include <map>
#include <iterator>
#include <tuple>
namespace media {
inline constexpr std::size_t long_anchor_limit=48,long_hypothesis_limit=48;
struct LongVideoReview {
    VideoReview review;
    VideoDetailEvidence fine;
    std::size_t anchor_checks{},frame_checks{};
};
// Piecewise fixed-rate hypotheses (1:1, 1:2, 2:1). The coarse anchor vote
// only proposes timing; actual decoded fine structure must agree. Retain
// disjoint supported intervals without a fixed count cutoff.
inline LongVideoReview review_long_video(const VideoObservation& a,const VideoObservation& b,
    std::stop_token stop={}){
    review_detail::validate(a);review_detail::validate(b);
    if(a.period_ms!=b.period_ms)throw std::invalid_argument("Incompatible long timeline periods");
    LongVideoReview out;out.review.period_ms=a.period_ms;
    const auto n=a.samples.size(),m=b.samples.size();
    constexpr std::array<std::pair<int,int>,3> rates{{{1,1},{1,2},{2,1}}};
    using Hypothesis=std::tuple<int,int,int>; // left step, right step, intercept
    std::map<Hypothesis,unsigned> votes;
    const auto propose=[&](std::size_t i,std::size_t j){
        ++out.anchor_checks;
        if(compare_grids(a.samples[i].frame.grid,b.samples[j].frame.grid)<.97)return;
        for(const auto& [da,db]:rates){
            const int offset=da*static_cast<int>(j)-db*static_cast<int>(i);
            ++votes[{da,db,offset}];
        }
        if(votes.size()>524288)throw std::runtime_error("Long timeline hypothesis budget");
    };
    const auto left_anchors=select_video_anchors(a,long_anchor_limit);
    std::vector<bool> voted_left(n);
    for(auto i:left_anchors){
        if(stop.stop_requested())throw Cancelled{};
        if(!review_detail::textured(a.samples[i].frame.grid))continue;
        voted_left[i]=true;
        for(std::size_t j=0;j<m;++j){
            if((j&255u)==0&&stop.stop_requested())throw Cancelled{};
            propose(i,j);
        }
    }
    // Query the other direction as well: sparse anchors in a long
    // original must not be the only way to discover a short excerpt.
    for(auto j:select_video_anchors(b,long_anchor_limit)){
        if(stop.stop_requested())throw Cancelled{};
        if(!review_detail::textured(b.samples[j].frame.grid))continue;
        for(std::size_t i=0;i<n;++i){
            if((i&255u)==0&&stop.stop_requested())throw Cancelled{};
            if(!voted_left[i])propose(i,j);
        }
    }
    std::vector<std::pair<Hypothesis,unsigned>> hypotheses;
    for(const auto& rate:rates){
        std::vector<std::pair<Hypothesis,unsigned>> ordered;
        for(const auto& vote:votes)if(std::get<0>(vote.first)==rate.first&&std::get<1>(vote.first)==rate.second&&vote.second>=2)
            ordered.push_back(vote);
        std::sort(ordered.begin(),ordered.end(),[](const auto& l,const auto& r){
            if(l.second!=r.second)return l.second>r.second;
            const auto x=std::get<2>(l.first),y=std::get<2>(r.first);
            return std::abs(x)!=std::abs(y)?std::abs(x)<std::abs(y):x<y;
        });
        if(ordered.size()>long_hypothesis_limit/rates.size()){
            out.review.search_incomplete=true;
            ordered.resize(long_hypothesis_limit/rates.size());
        }
        hypotheses.insert(hypotheses.end(),ordered.begin(),ordered.end());
    }
    struct Run {VideoReviewSegment segment;VideoDetailEvidence detail;};
    std::vector<Run> runs;
    const auto better=[](const Run& l,const Run& r){
        if(l.segment.matched!=r.segment.matched)return l.segment.matched>r.segment.matched;
        if(l.segment.mean_similarity!=r.segment.mean_similarity)return l.segment.mean_similarity>r.segment.mean_similarity;
        return std::tie(l.segment.left_first,l.segment.right_first,l.segment.left_last,l.segment.right_last)<
            std::tie(r.segment.left_first,r.segment.right_first,r.segment.left_last,r.segment.right_last);
    };
    for(const auto& vote:hypotheses){
        if(stop.stop_requested())throw Cancelled{};
        const auto [da,db,offset]=vote.first;
        std::size_t ia{},ib{};
        for(;ia<n;++ia){
            const int numerator=db*static_cast<int>(ia)+offset;
            if(numerator>=0&&numerator%da==0){ib=static_cast<std::size_t>(numerator/da);break;}
        }
        if(ia>=n||ib>=m)continue;
        const auto sa=static_cast<std::size_t>(da),sb=static_cast<std::size_t>(db);
        std::size_t run{},texture{},begin_a{},begin_b{},last_a{},last_b{};
        double sum{},luma{},gradient{};
        const auto finish=[&]{
            if(run>=3&&texture>=3){
                const auto count=static_cast<double>(run);
                const auto textured=static_cast<double>(texture);
                runs.push_back({{begin_a,last_a,begin_b,last_b,run,sum/count,
                    static_cast<double>(da)/db,VideoSpatialMode::full},
                    {run,texture,0,1.,luma/count,gradient/textured,true}});
                if(runs.size()>262144)throw std::runtime_error("Long timeline interval budget");
            }
            run=texture=0;sum=luma=gradient=0;
        };
        for(;ia<n&&ib<m;ia+=sa,ib+=sb){
            if(stop.stop_requested())throw Cancelled{};
            ++out.frame_checks;
            const auto& x=a.samples[ia];const auto& y=b.samples[ib];
            const auto coarse=compare_grids(x.frame.grid,y.frame.grid);
            DetailEvidence detail;
            if(coarse>=.97&&x.has_detail&&y.has_detail)detail=compare_detail(x.detail,y.detail,0);
            if(detail.luma_similarity<.94||(detail.informative&&detail.gradient_cosine<.85)){finish();continue;}
            if(!run){begin_a=ia;begin_b=ib;}
            last_a=ia;last_b=ib;
            ++run;sum+=coarse;luma+=detail.luma_similarity;
            if(detail.informative){++texture;gradient+=detail.gradient_cosine;}
        }
        finish();
    }
    std::sort(runs.begin(),runs.end(),better);
    double luma{},gradient{};
    std::map<std::size_t,std::size_t> used_left,used_right;
    const auto intersects=[](const auto& intervals,std::size_t lo,std::size_t hi){
        const auto it=intervals.upper_bound(hi);
        return it!=intervals.begin()&&std::prev(it)->second>=lo;
    };
    for(const auto& run:runs){
        if(stop.stop_requested())throw Cancelled{};
        const auto& s=run.segment;
        if(intersects(used_left,s.left_first,s.left_last)||intersects(used_right,s.right_first,s.right_last))continue;
        used_left.emplace(s.left_first,s.left_last);used_right.emplace(s.right_first,s.right_last);
        out.review.segments.push_back(s);
        out.review.left_coverage+=static_cast<double>(s.left_last-s.left_first+1)/static_cast<double>(n);
        out.review.right_coverage+=static_cast<double>(s.right_last-s.right_first+1)/static_cast<double>(m);
        out.fine.matched+=run.detail.matched;out.fine.textured_matches+=run.detail.textured_matches;
        luma+=run.detail.mean_luma*static_cast<double>(run.detail.matched);
        gradient+=run.detail.mean_gradient*static_cast<double>(run.detail.textured_matches);
    }
    if(out.fine.matched){
        out.fine.coverage=static_cast<double>(out.fine.matched)/static_cast<double>(std::min(n,m));
        out.fine.mean_luma=luma/static_cast<double>(out.fine.matched);
        out.fine.mean_gradient=gradient/static_cast<double>(out.fine.textured_matches);
        out.fine.verified=true;
    }
    out.review.left_verified_coverage=static_cast<double>(out.fine.matched)/static_cast<double>(n);
    out.review.right_verified_coverage=static_cast<double>(out.fine.matched)/static_cast<double>(m);
    out.review.search_work=out.anchor_checks+out.frame_checks;
    out.fine.checked_cells=out.frame_checks;
    return out;
}
}
