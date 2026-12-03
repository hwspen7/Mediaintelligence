#pragma once
#include "video_processing/video_review.hpp"
#include <map>
#include <iterator>
#include <tuple>
namespace media {
inline constexpr std::size_t variable_max_step=256;
struct VariableSpeedReview {
    VideoReview review;
    std::size_t checked_cells{},alignment_work{};
    bool attempted{};
    bool band_limited{}; // either explicit candidate or alignment budget exhausted
};
namespace variable_detail {
struct Anchor {std::size_t i{},j{};double score{};bool texture{};};
struct Chain {std::size_t count{},texture{},start_i{},start_j{};double sum{};bool motion{};};
inline bool better(const Chain& a,const Chain& b){
    if(a.count!=b.count)return a.count>b.count;
    if(a.sum!=b.sum)return a.sum>b.sum;
    return std::tie(a.start_i,a.start_j)<std::tie(b.start_i,b.start_j);
}
inline bool intersects(const std::map<std::size_t,std::size_t>& ranges,std::size_t lo,std::size_t hi){
    auto it=ranges.upper_bound(hi);
    return it!=ranges.begin()&&std::prev(it)->second>=lo;
}
}
// Sparse full-frame local alignment with independent fine-detail evidence.
// Supports different sampling clocks, long single-axis jumps, reordered
// excerpts and residual re-extraction after accepted intervals are masked.
// Interval coverage includes skipped samples; verified coverage counts only
// independently matched anchors. This never authorizes a whole-copy edge.
inline VariableSpeedReview review_variable_speed(const VideoObservation& a,const VideoObservation& b,
    std::size_t budget=262144,std::stop_token stop={},std::size_t transition_budget=0){
    using namespace variable_detail;
    review_detail::validate(a);review_detail::validate(b);
    if(budget>1048576||transition_budget>33554432)throw std::invalid_argument("Variable speed policy");
    VariableSpeedReview out;out.review.period_ms=a.period_ms;out.review.right_period_ms=b.period_ms;
    const auto n=a.samples.size(),m=b.samples.size();
    if(n<4||m<4)return out;
    out.attempted=true;
    if(!budget){out.band_limited=true;out.review.search_incomplete=true;return out;}
    if(!transition_budget)transition_budget=std::min<std::size_t>(16777216,budget*32);
    constexpr std::size_t projections=16,block=visual_dimensions/projections;
    static_assert(block*projections==visual_dimensions);
    using Projection=std::array<double,projections>;
    const auto project=[](const VisualGrid& g){
        Projection p{};
        for(std::size_t k=0;k<projections;++k)
            for(std::size_t i=0;i<block;++i)p[k]+=static_cast<double>(g.values[k*block+i])/block;
        return p;
    };
    using Key=std::pair<double,std::size_t>;
    std::array<std::vector<Key>,projections> index;
    std::vector<Projection> right;right.reserve(m);
    for(std::size_t j=0;j<m;++j){
        if(stop.stop_requested())throw Cancelled{};
        const auto p=project(b.samples[j].frame.grid);
        right.push_back(p);
        for(std::size_t k=0;k<projections;++k)index[k].emplace_back(p[k],j);
    }
    for(auto& column:index)std::sort(column.begin(),column.end());
    constexpr double threshold=.97,rmse=1-threshold;
    const double radius=rmse*std::sqrt(static_cast<double>(projections))+1e-8;
    std::vector<Anchor> anchors;
    for(std::size_t i=0;i<n&&!out.band_limited;++i){
        if(stop.stop_requested())throw Cancelled{};
        const auto p=project(a.samples[i].frame.grid);
        using Iterator=std::vector<Key>::const_iterator;
        Iterator lo{},hi{};
        auto fewest=m+1;
        for(std::size_t k=0;k<projections;++k){
            const auto& v=index[k];
            const auto first=std::lower_bound(v.begin(),v.end(),Key{p[k]-radius,0});
            const auto last=std::upper_bound(v.begin(),v.end(),Key{p[k]+radius,m});
            const auto count=static_cast<std::size_t>(last-first);
            if(count<fewest){fewest=count;lo=first;hi=last;}
        }
        const auto row_start=anchors.size();
        for(auto it=lo;it!=hi;++it){
            if(out.checked_cells==budget){out.band_limited=true;break;}
            ++out.checked_cells;
            if(stop.stop_requested())throw Cancelled{};
            const auto j=it->second;
            double lower{};
            for(std::size_t k=0;k<projections;++k){const auto d=p[k]-right[j][k];lower+=d*d;}
            if(lower>projections*(rmse*rmse+1e-10))continue;
            const auto& x=a.samples[i];const auto& y=b.samples[j];
            if(!x.has_detail||!y.has_detail)continue;
            const auto score=compare_grids(x.frame.grid,y.frame.grid);
            if(score<threshold)continue;
            const auto detail=compare_detail(x.detail,y.detail,0);
            if(detail.luma_similarity<.94||(detail.informative&&detail.gradient_cosine<.85))continue;
            anchors.push_back({i,j,score,detail.informative});
        }
        std::sort(anchors.begin()+static_cast<std::ptrdiff_t>(row_start),anchors.end(),
            [](const Anchor& x,const Anchor& y){return x.j<y.j;});
    }
    if(anchors.empty()){out.review.search_incomplete=out.band_limited;return out;}
    // Sorted sparse adjacency: range queries visit actual verified anchors,
    // not all 256 hypothetical steps. Both indices store immutable IDs.
    std::vector<std::vector<std::size_t>> rows(n),cols(m);
    for(std::size_t k=0;k<anchors.size();++k){
        rows[anchors[k].i].push_back(k);cols[anchors[k].j].push_back(k);
    }
    std::vector<Chain> states(anchors.size());
    std::vector<std::size_t> blocked_left(n+1),blocked_right(m+1);
    std::map<std::size_t,std::size_t> used_left,used_right;
    const auto charge=[&](std::size_t amount=1){
        if(amount>transition_budget-out.alignment_work){out.band_limited=true;return false;}
        out.alignment_work+=amount;return true;
    };
    std::size_t covered_left{},covered_right{},matched{};
    bool alignment_exhausted=false;
    for(;;){
        if(stop.stop_requested())throw Cancelled{};
        if(!charge(anchors.size()+n+m)){alignment_exhausted=true;break;}
        std::fill(blocked_left.begin(),blocked_left.end(),0);
        std::fill(blocked_right.begin(),blocked_right.end(),0);
        for(const auto& [lo,hi]:used_left)for(auto k=lo;k<=hi;++k)blocked_left[k+1]=1;
        for(const auto& [lo,hi]:used_right)for(auto k=lo;k<=hi;++k)blocked_right[k+1]=1;
        for(std::size_t k=1;k<=n;++k)blocked_left[k]+=blocked_left[k-1];
        for(std::size_t k=1;k<=m;++k)blocked_right[k]+=blocked_right[k-1];
        std::fill(states.begin(),states.end(),Chain{});
        std::vector<std::size_t> endpoints;
        for(std::size_t k=0;k<anchors.size()&&!alignment_exhausted;++k){
            if(stop.stop_requested())throw Cancelled{};
            const auto& x=anchors[k];const auto i=x.i,j=x.j;
            if(blocked_left[i+1]!=blocked_left[i]||blocked_right[j+1]!=blocked_right[j])continue;
            Chain c{1,x.texture?1u:0u,i,j,x.score,false};
            const auto extend=[&](std::size_t prev){
                if(!charge()){alignment_exhausted=true;return;}
                const auto& y=anchors[prev];
                if(!states[prev].count||blocked_left[i+1]!=blocked_left[y.i]||
                    blocked_right[j+1]!=blocked_right[y.j])return;
                auto candidate=states[prev];
                ++candidate.count;candidate.texture+=x.texture?1u:0u;candidate.sum+=x.score;
                if(!candidate.motion)candidate.motion=
                    compare_grids(a.samples[candidate.start_i].frame.grid,a.samples[i].frame.grid)<.995&&
                    compare_grids(b.samples[candidate.start_j].frame.grid,b.samples[j].frame.grid)<.995;
                if(better(candidate,c))c=candidate;
            };
            const auto visit=[&](const auto& ids,std::size_t begin,std::size_t end,bool column){
                if(begin>end||alignment_exhausted)return;
                if(!charge()){alignment_exhausted=true;return;}
                const auto coordinate=[&](std::size_t id){return column?anchors[id].i:anchors[id].j;};
                auto it=std::lower_bound(ids.begin(),ids.end(),begin,
                    [&](std::size_t id,std::size_t value){return coordinate(id)<value;});
                for(;it!=ids.end()&&coordinate(*it)<=end&&!alignment_exhausted;++it)extend(*it);
            };
            if(i&&j){
                visit(rows[i-1],j>variable_max_step?j-variable_max_step:0,j-1,false);
                if(i>=2)visit(cols[j-1],i>variable_max_step?i-variable_max_step:0,i-2,true);
                for(std::size_t di=2;di<=4&&di<=i&&!alignment_exhausted;++di)
                    if(j>=2)visit(rows[i-di],j>4?j-4:0,j-2,false);
            }
            states[k]=c;
            const auto sa=i-c.start_i+1,sb=j-c.start_j+1;
            if(c.count>=4&&c.texture>=3&&c.motion&&c.count*2>=std::min(sa,sb))endpoints.push_back(k);
        }
        // Charge sort work as well as DP transitions. On exhaustion return
        // only already accepted segments and explicitly mark incompleteness.
        std::size_t levels{};
        for(auto count=endpoints.size();count>1;count=(count+1)/2)++levels;
        if(!charge(endpoints.size()*(levels+1))){alignment_exhausted=true;break;}
        std::sort(endpoints.begin(),endpoints.end(),[&](std::size_t x,std::size_t y){
            if(better(states[x],states[y]))return true;
            if(better(states[y],states[x]))return false;
            return std::tie(anchors[x].i,anchors[x].j)<std::tie(anchors[y].i,anchors[y].j);
        });
        bool accepted=false;
        for(const auto k:endpoints){
            if(stop.stop_requested())throw Cancelled{};
            const auto& c=states[k];const auto& x=anchors[k];
            if(intersects(used_left,c.start_i,x.i)||intersects(used_right,c.start_j,x.j))continue;
            used_left.emplace(c.start_i,x.i);used_right.emplace(c.start_j,x.j);
            const auto sa=x.i-c.start_i+1,sb=x.j-c.start_j+1;
            out.review.segments.push_back({c.start_i,x.i,c.start_j,x.j,c.count,c.sum/static_cast<double>(c.count),
                (static_cast<double>(sa-1)*a.period_ms)/(static_cast<double>(sb-1)*b.period_ms),VideoSpatialMode::full});
            covered_left+=sa;covered_right+=sb;matched+=c.count;accepted=true;
        }
        if(alignment_exhausted||!accepted||covered_left==n||covered_right==m)break;
        // The strongest chain may have hidden valid subchains. Rebuild on
        // residual intervals instead of imposing a fixed segment count.
    }
    if(alignment_exhausted)out.band_limited=true;
    std::sort(out.review.segments.begin(),out.review.segments.end(),[](const auto& x,const auto& y){
        return x.left_first<y.left_first;
    });
    out.review.left_coverage=static_cast<double>(covered_left)/static_cast<double>(n);
    out.review.right_coverage=static_cast<double>(covered_right)/static_cast<double>(m);
    out.review.search_incomplete=out.band_limited;out.review.search_work=out.alignment_work;
    out.review.left_verified_coverage=static_cast<double>(matched)/static_cast<double>(n);
    out.review.right_verified_coverage=static_cast<double>(matched)/static_cast<double>(m);
    return out;
}
}
