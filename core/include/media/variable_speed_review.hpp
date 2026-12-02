#pragma once
#include "media/video_review.hpp"
#include <map>
#include <tuple>
namespace media {
struct VariableSpeedReview {
    VideoReview review;
    std::size_t checked_cells{};
    bool attempted{};
    bool band_limited{}; // legacy field: true means the explicit work budget was exhausted
};
// Projection lower bounds eliminate pairs that cannot pass the existing
// RGB RMSE gate. No global duration-ratio corridor or constant speed
// hypothesis is required. Sparse monotone chains use independently verified
// detail and at most sixteen sampling intervals per transition.
inline VariableSpeedReview review_variable_speed(const VideoObservation& a,const VideoObservation& b,
    std::size_t budget=262144,std::stop_token stop={}){
    review_detail::validate(a);review_detail::validate(b);
    if(a.period_ms!=b.period_ms||budget>1048576)throw std::invalid_argument("Variable speed policy");
    VariableSpeedReview out;out.review.period_ms=a.period_ms;
    const auto n=a.samples.size(),m=b.samples.size();
    if(n<4||m<4||!budget)return out;
    out.attempted=true;
    constexpr std::size_t projections=16,block=visual_dimensions/projections,max_step=16;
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
    struct Cell {
        std::size_t count{},texture{},start_i{},start_j{};
        double sum{};
        bool motion{};
    };
    std::array<std::map<std::size_t,Cell>,max_step+1> rows;
    struct Endpoint {Cell chain;std::size_t i{},j{};};
    std::vector<Endpoint> endpoints;
    const auto better=[](const Cell& l,const Cell& r){
        return l.count!=r.count?l.count>r.count:l.sum>r.sum;
    };
    constexpr double threshold=.97,rmse=1-threshold;
    // Jensen: mean of squared projection deltas <= original RGB MSE.
    const double radius=rmse*std::sqrt(static_cast<double>(projections))+1e-8;
    for(std::size_t i=0;i<n&&!out.band_limited;++i){
        if(stop.stop_requested())throw Cancelled{};
        auto& row=rows[i%rows.size()];row.clear();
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
            Cell c{1,detail.informative?1u:0u,i,j,score,false};
            const auto extend=[&](std::size_t di,std::size_t dj){
                if(i<di||j<dj)return;
                const auto& old=rows[(i-di)%rows.size()];
                const auto found=old.find(j-dj);
                if(found==old.end())return;
                auto candidate=found->second;
                ++candidate.count;candidate.texture+=detail.informative?1u:0u;candidate.sum+=score;
                if(!candidate.motion)candidate.motion=compare_grids(a.samples[candidate.start_i].frame.grid,x.frame.grid)<.995&&
                    compare_grids(b.samples[candidate.start_j].frame.grid,y.frame.grid)<.995;
                if(better(candidate,c))c=candidate;
            };
            for(std::size_t k=1;k<=max_step;++k){extend(1,k);if(k>1)extend(k,1);}
            // Permit short simultaneous omissions without allowing unbounded edits.
            for(std::size_t di=2;di<=4;++di)for(std::size_t dj=2;dj<=4;++dj)extend(di,dj);
            row.emplace(j,c);
            const auto sa=i-c.start_i+1,sb=j-c.start_j+1;
            if(c.count>=4&&c.texture>=3&&c.motion&&c.count*2>=std::min(sa,sb))
                endpoints.push_back({c,i,j});
        }
    }
    // Prefer strongest independently supported chains. Disjoint intervals
    // on both timelines prevent double counting, including reordered edits.
    // This is greedy extraction, not a globally optimal edit decomposition.
    std::sort(endpoints.begin(),endpoints.end(),[&](const Endpoint& x,const Endpoint& y){
        if(better(x.chain,y.chain))return true;
        if(better(y.chain,x.chain))return false;
        return std::tie(x.chain.start_i,x.chain.start_j,x.i,x.j)<
            std::tie(y.chain.start_i,y.chain.start_j,y.i,y.j);
    });
    std::size_t covered_left{},covered_right{};
    for(const auto& e:endpoints){
        if(stop.stop_requested())throw Cancelled{};
        const auto& c=e.chain;
        bool overlaps=false;
        for(const auto& segment:out.review.segments){
            if((c.start_i<=segment.left_last&&segment.left_first<=e.i)||
               (c.start_j<=segment.right_last&&segment.right_first<=e.j)){
                overlaps=true;break;
            }
        }
        if(overlaps)continue;
        const auto sa=e.i-c.start_i+1,sb=e.j-c.start_j+1;
        out.review.segments.push_back({c.start_i,e.i,c.start_j,e.j,c.count,
            c.sum/static_cast<double>(c.count),static_cast<double>(sa-1)/static_cast<double>(sb-1),VideoSpatialMode::full});
        covered_left+=sa;covered_right+=sb;
        if(out.review.segments.size()==4)break;
    }
    std::sort(out.review.segments.begin(),out.review.segments.end(),[](const auto& x,const auto& y){
        return x.left_first<y.left_first;
    });
    out.review.left_coverage=static_cast<double>(covered_left)/static_cast<double>(n);
    out.review.right_coverage=static_cast<double>(covered_right)/static_cast<double>(m);
    return out;
}
}
