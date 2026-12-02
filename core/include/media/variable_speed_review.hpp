#pragma once
#include "media/video_review.hpp"
namespace media {
struct VariableSpeedReview {
    VideoReview review;
    std::size_t checked_cells{};
    bool attempted{};
    bool band_limited{};
};
// Local monotone alignment with variable steps. For large matrices the
// search uses a bounded duration-ratio corridor; missed off-corridor
// matches are possible. Never establishes whole-copy authority.
inline VariableSpeedReview review_variable_speed(const VideoObservation& a,const VideoObservation& b,
    std::size_t budget=262144,std::stop_token stop={}){
    review_detail::validate(a);review_detail::validate(b);
    if(a.period_ms!=b.period_ms||budget>1048576)throw std::invalid_argument("Variable speed policy");
    VariableSpeedReview out;out.review.period_ms=a.period_ms;
    const auto n=a.samples.size(),m=b.samples.size();
    if(n<4||m<4||budget/n<9)return out;
    const bool band=n*m>budget;
    const auto width=band?std::min<std::size_t>(65,budget/n):m;
    out.attempted=true;out.band_limited=band;
    struct Cell{
        std::size_t count{},texture{},start_i{},start_j{};
        double sum{};
        bool motion{};
    };
    struct Row{std::size_t begin{};std::vector<Cell> cells;};
    std::array<Row,5> rows;
    constexpr std::array<std::pair<unsigned,unsigned>,7> steps{{{1,1},{1,2},{2,1},{1,3},{3,1},{1,4},{4,1}}};
    Cell best;std::size_t bi{},bj{};
    const auto better=[](const Cell& l,const Cell& r){
        return l.count!=r.count?l.count>r.count:l.sum>r.sum;
    };
    for(std::size_t i=0;i<n;++i){
        if(stop.stop_requested())throw Cancelled{};
        const auto center=i*(m-1)/(n-1);
        const auto begin=band?std::min(m-width,center>width/2?center-width/2:0):0;
        auto& row=rows[i%rows.size()];row.begin=begin;row.cells.assign(width,{});
        for(std::size_t j=begin;j<begin+width;++j){
            ++out.checked_cells;
            const auto& x=a.samples[i];const auto& y=b.samples[j];
            if(!x.has_detail||!y.has_detail)continue;
            const auto score=compare_grids(x.frame.grid,y.frame.grid);
            if(score<.97)continue;
            const auto detail=compare_detail(x.detail,y.detail,0);
            if(detail.luma_similarity<.94||(detail.informative&&detail.gradient_cosine<.85))continue;
            Cell c{1,detail.informative?1u:0u,i,j,score,false};
            for(const auto& [di,dj]:steps){
                if(i<di||j<dj)continue;
                const auto& old=rows[(i-di)%rows.size()];
                const auto k=j-dj;
                if(k<old.begin||k-old.begin>=old.cells.size())continue;
                auto candidate=old.cells[k-old.begin];
                if(!candidate.count)continue;
                ++candidate.count;candidate.texture+=detail.informative?1u:0u;candidate.sum+=score;
                if(!candidate.motion)
                    candidate.motion=compare_grids(a.samples[candidate.start_i].frame.grid,x.frame.grid)<.995&&
                        compare_grids(b.samples[candidate.start_j].frame.grid,y.frame.grid)<.995;
                if(better(candidate,c))c=candidate;
            }
            row.cells[j-begin]=c;
            const auto sa=i-c.start_i+1,sb=j-c.start_j+1;
            if(c.count>=4&&c.texture>=3&&c.motion&&c.count*2>=std::min(sa,sb)&&better(c,best)){
                best=c;bi=i;bj=j;
            }
        }
    }
    if(best.count){
        const auto sa=bi-best.start_i+1,sb=bj-best.start_j+1;
        out.review.segments.push_back({best.start_i,bi,best.start_j,bj,best.count,
            best.sum/static_cast<double>(best.count),static_cast<double>(sa-1)/static_cast<double>(sb-1),VideoSpatialMode::full});
        out.review.left_coverage=static_cast<double>(sa)/static_cast<double>(n);
        out.review.right_coverage=static_cast<double>(sb)/static_cast<double>(m);
    }
    return out;
}
}
