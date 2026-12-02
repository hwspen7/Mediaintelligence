#pragma once
#include "media/video_review.hpp"
#include <tuple>
namespace media {
// Review-only edit mapping. Source intervals may be reused; destination
// intervals may not overlap. No complete-copy or mutation authorization.
enum class EditSpatial : unsigned { full, rotate90, rotate180, rotate270, source_center, target_center, interior };
struct EditSegment {
    std::size_t source_first{},source_last{},target_first{},target_last{},matched{};
    double mean_similarity{},speed_ratio{};
    EditSpatial spatial{};
    bool reverse{};
};
struct EditReview {
    std::vector<EditSegment> segments;
    std::size_t pair_checks{},transition_checks{},candidates{};
    double source_verified_coverage{},target_verified_coverage{},source_interval_coverage{},target_interval_coverage{};
    bool incomplete{};
};
namespace edit_detail {
inline std::pair<unsigned,unsigned> rotate(unsigned x,unsigned y,unsigned side,unsigned turn){
    switch(turn){case 1:return {y,side-1-x};case 2:return {side-1-x,side-1-y};
        case 3:return {side-1-y,x};default:return {x,y};}
}
inline double rgb_score(const VisualGrid& a,const VisualGrid& b,EditSpatial mode){
    if(mode==EditSpatial::full)return compare_grids(a,b);
    if(mode==EditSpatial::source_center)return review_detail::spatial_score(a,b,VideoSpatialMode::left_center_crop);
    if(mode==EditSpatial::target_center)return review_detail::spatial_score(a,b,VideoSpatialMode::right_center_crop);
    if(mode==EditSpatial::interior)return review_detail::spatial_score(a,b,VideoSpatialMode::interior);
    const auto turn=static_cast<unsigned>(mode);
    auto rotated=b;
    if(turn%2)std::swap(rotated.width,rotated.height);
    for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x){
        const auto [u,v]=rotate(x,y,8,turn);
        for(unsigned c=0;c<3;++c)rotated.values[(y*8+x)*3+c]=b.values[(v*8+u)*3+c];
    }
    return compare_grids(a,rotated);
}
inline DetailEvidence fine(const ImageDetail& a,const ImageDetail& b,EditSpatial mode){
    if(mode<=EditSpatial::rotate270)return compare_detail(a,b,static_cast<unsigned>(mode));
    // Compare at the smaller observable spatial scale. No fabricated detail.
    const auto normalize=[](const ImageDetail& src,bool crop){
        ImageDetail out;
        for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x){
            double v{};
            if(crop)v=src.luma[(y+8)*32+x+8];
            else for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx)
                v+=static_cast<double>(src.luma[(2*y+dy)*32+2*x+dx])*.25;
            for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx)
                out.luma[(2*y+dy)*32+2*x+dx]=static_cast<float>(v);
        }
        return out;
    };
    return compare_detail(normalize(a,mode!=EditSpatial::target_center),
                          normalize(b,mode!=EditSpatial::source_center),0);
}
struct Node {
    std::size_t source{},target{},previous{},count{},start_source{},start_target{};
    double sum{};
    bool motion{};
};
struct Candidate {
    EditSegment segment;
    std::size_t node{};
};
struct Objective {std::size_t count{},segments{};double score{};};
inline bool better(Objective a,Objective b){
    if(a.count!=b.count)return a.count>b.count;
    if(a.score!=b.score)return a.score>b.score;
    return a.segments<b.segments;
}
// Exact weighted interval scheduling over the enumerated candidates. The
// target timeline is exclusive; source reuse is intentional.
inline std::vector<std::size_t> select(std::vector<Candidate>& c){
    std::sort(c.begin(),c.end(),[](const auto& a,const auto& b){
        const auto& x=a.segment;const auto& y=b.segment;
        return std::tie(x.target_last,x.target_first,x.source_first,x.source_last,x.reverse,x.spatial,a.node)<
               std::tie(y.target_last,y.target_first,y.source_first,y.source_last,y.reverse,y.spatial,b.node);
    });
    std::vector<std::size_t> ends,previous(c.size());ends.reserve(c.size());
    for(const auto& x:c)ends.push_back(x.segment.target_last);
    std::vector<Objective> best(c.size()+1);
    std::vector<bool> take(c.size());
    for(std::size_t i=0;i<c.size();++i){
        const auto& s=c[i].segment;
        const auto p=static_cast<std::size_t>(std::lower_bound(ends.begin(),ends.begin()+static_cast<std::ptrdiff_t>(i),s.target_first)-ends.begin());
        previous[i]=p;
        auto x=best[p];x.count+=s.matched;x.score+=s.mean_similarity*static_cast<double>(s.matched);++x.segments;
        take[i]=better(x,best[i]);best[i+1]=take[i]?x:best[i];
    }
    std::vector<std::size_t> result;
    for(auto i=c.size();i;){if(take[i-1]){result.push_back(i-1);i=previous[i-1];}else --i;}
    std::reverse(result.begin(),result.end());return result;
}
}
inline EditReview review_edits(const VideoObservation& a,const VideoObservation& b,
    std::size_t pair_budget=262144,std::size_t transition_budget=8388608,std::stop_token stop={}){
    using namespace edit_detail;
    review_detail::validate(a);review_detail::validate(b);
    if(pair_budget>1048576||transition_budget>33554432)throw std::invalid_argument("Edit review budget");
    EditReview out;
    const auto n=a.samples.size(),m=b.samples.size();
    if(n<4||m<4)return out;
    if(!pair_budget||!transition_budget){out.incomplete=true;return out;}
    // Bound all per-mode matrices before allocation; use the scalable
    // sparse legacy path separately for very long timelines.
    if(n>pair_budget/m){out.incomplete=true;return out;}
    const auto cells=n*m;
    constexpr auto none=std::numeric_limits<std::size_t>::max();
    std::vector<Node> nodes;
    std::vector<Candidate> candidates;
    for(unsigned mode_index=0;mode_index<7&&!out.incomplete;++mode_index){
        const auto mode=static_cast<EditSpatial>(mode_index);
        if(cells>pair_budget-out.pair_checks){out.incomplete=true;break;}
        std::vector<double> scores(cells);
        for(std::size_t j=0;j<m;++j)for(std::size_t i=0;i<n;++i){
            if(stop.stop_requested())throw Cancelled{};
            ++out.pair_checks;
            const auto& x=a.samples[i];const auto& y=b.samples[j];
            if(!x.has_detail||!y.has_detail)continue;
            const auto coarse=rgb_score(x.frame.grid,y.frame.grid,mode);
            if(coarse<.97)continue;
            const auto d=fine(x.detail,y.detail,mode);
            if(d.informative&&d.luma_similarity>=.94&&d.gradient_cosine>=.85)
                scores[j*n+i]=(coarse+d.luma_similarity)*.5;
        }
        for(unsigned direction=0;direction<2&&!out.incomplete;++direction){
            const bool reverse=direction==1;
            const auto source=[&](std::size_t i){return reverse?n-1-i:i;};
            std::vector<std::size_t> ids(cells,none);
            for(std::size_t j=0;j<m&&!out.incomplete;++j)for(std::size_t i=0;i<n&&!out.incomplete;++i){
                if(stop.stop_requested())throw Cancelled{};
                const auto original=source(i);
                const auto score=scores[j*n+original];
                if(!score)continue;
                Node best{original,j,none,1,original,j,score,false};
                const auto extend=[&](std::size_t di,std::size_t dj){
                    if(out.incomplete||di>i||dj>j)return;
                    if(out.transition_checks==transition_budget){out.incomplete=true;return;}
                    ++out.transition_checks;
                    const auto p=ids[(j-dj)*n+i-di];
                    if(p==none)return;
                    const auto& prev=nodes[p];
                    auto candidate=prev;candidate.source=original;candidate.target=j;
                    candidate.previous=p;++candidate.count;candidate.sum+=score;
                    candidate.motion=candidate.motion||(
                        compare_grids(a.samples[prev.source].frame.grid,a.samples[original].frame.grid)<.995&&
                        compare_grids(b.samples[prev.target].frame.grid,b.samples[j].frame.grid)<.995);
                    if(candidate.count>best.count||(candidate.count==best.count&&candidate.sum>best.sum))best=candidate;
                };
                for(std::size_t k=1;k<=16&&!out.incomplete;++k){extend(1,k);if(k>1)extend(k,1);}
                for(std::size_t di=2;di<=4&&!out.incomplete;++di)for(std::size_t dj=2;dj<=4;++dj)extend(di,dj);
                if(out.incomplete)break;
                const auto id=nodes.size();ids[j*n+i]=id;nodes.push_back(best);
                const auto lo=std::min(best.start_source,original),hi=std::max(best.start_source,original);
                const auto sa=hi-lo+1,sb=j-best.start_target+1;
                if(best.count>=4&&best.motion&&best.count*2>=std::min(sa,sb)){
                    candidates.push_back({{lo,hi,best.start_target,j,best.count,best.sum/static_cast<double>(best.count),
                        static_cast<double>(sa-1)*a.period_ms/(static_cast<double>(sb-1)*b.period_ms),mode,reverse},id});
                }
            }
        }
    }
    out.candidates=candidates.size();
    std::vector<bool> sv(n),tv(m),si(n),ti(m);
    for(auto k:select(candidates)){
        if(stop.stop_requested())throw Cancelled{};
        const auto& c=candidates[k];out.segments.push_back(c.segment);
        for(auto p=c.segment.source_first;p<=c.segment.source_last;++p)si[p]=true;
        for(auto p=c.segment.target_first;p<=c.segment.target_last;++p)ti[p]=true;
        for(auto p=c.node;p!=none;p=nodes[p].previous){sv[nodes[p].source]=true;tv[nodes[p].target]=true;}
    }
    const auto fraction=[](const auto& v){return static_cast<double>(std::count(v.begin(),v.end(),true))/static_cast<double>(v.size());};
    out.source_verified_coverage=fraction(sv);out.target_verified_coverage=fraction(tv);
    out.source_interval_coverage=fraction(si);out.target_interval_coverage=fraction(ti);
    return out;
}
}
