#pragma once
#include "video_processing/video_review.hpp"
#include "video_processing/video_spatial_registration.hpp"
#include <tuple>
#include <map>
#include <set>
#include <numeric>
#include <unordered_map>
namespace media {
// Review-only edit mapping. Source intervals may be reused; destination
// intervals may not overlap. No complete-copy or mutation authorization.
enum class EditSpatial : unsigned { full, rotate90, rotate180, rotate270, source_center, target_center, interior, registered_crop, similarity, affine, projective, robust_overlay };
struct EditSegment {
    std::size_t source_first{},source_last{},target_first{},target_last{},matched{};
    double mean_similarity{},speed_ratio{};
    EditSpatial spatial{};
    bool reverse{};
    std::array<double,9> representative_transform{};
    std::size_t geometric_anchors{};
};
struct EditReview {
    std::vector<EditSegment> segments;
    std::size_t pair_checks{},transition_checks{},candidates{};
    double source_verified_coverage{},target_verified_coverage{},source_interval_coverage{},target_interval_coverage{};
    bool incomplete{};
    bool approximate_retrieval{},ambiguous{},source_ambiguous{},alternative_incomplete{};
    std::size_t alternative_matched{};
    double alternative_coverage_ratio{};
    std::size_t retrieval_work{},anchors{},geometry_checks{},geometry_postings{};
    bool geometry_approximate{},geometry_incomplete{},geometry_skipped_full_coverage{};
    std::size_t geometry_seed_checks{},geometry_shortlist_pruned{};
    std::size_t source_native_geometry_samples{},target_native_geometry_samples{};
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
    if(mode==EditSpatial::interior){
        double error{},aa{},bb{},ab{};
        for(unsigned y=4;y<28;++y)for(unsigned x=4;x<28;++x){
            const auto k=y*32+x;const auto delta=static_cast<double>(a.luma[k])-b.luma[k];error+=delta*delta;
            const auto add=[&](unsigned q){
                const auto da=static_cast<double>(a.luma[q])-a.luma[k],db=static_cast<double>(b.luma[q])-b.luma[k];
                aa+=da*da;bb+=db*db;ab+=da*db;
            };
            if(x<27)add(k+1);
            if(y<27)add(k+32);
        }
        const bool informative=aa>=.1&&bb>=.1;
        return {std::clamp(1-std::sqrt(error/576),0.,1.),
            informative?std::clamp(ab/std::sqrt(aa*bb),-1.,1.):0.,informative};
    }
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
namespace edit_detail {
using EditVector=std::array<float,visual_dimensions>;
inline EditVector retrieval_vector(const VisualGrid& g,EditSpatial mode,bool source){
    EditVector v{};
    const auto crop=mode==EditSpatial::source_center||mode==EditSpatial::target_center;
    const auto container=(mode==EditSpatial::source_center)==source;
    for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)for(unsigned c=0;c<3;++c){
        auto& value=v[(y*8+x)*3+c];
        if(crop){
            if(container)value=g.values[((y/2+2)*8+x/2+2)*3+c];
            else for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx)
                value+=g.values[((y/2*2+dy)*8+x/2*2+dx)*3+c]*.25f;
        }else if(mode==EditSpatial::interior&&(x==0||y==0||x==7||y==7))continue;
        else{
            const auto [u,w]=rotate(x,y,8,source?0:static_cast<unsigned>(mode)<=3?static_cast<unsigned>(mode):0);
            value=g.values[(w*8+u)*3+c];
        }
    }
    return v;
}
// Stable rank hashes. Identical projected grids share all bands. Approximate
// retrieval for changed grids is explicitly reported, never called exhaustive.
inline std::array<std::uint32_t,8> rank_keys(const EditVector& v){
    std::array<std::uint32_t,8> out{};
    std::uint32_t seed=1831565813u;
    for(unsigned band=0;band<8;++band){
        auto key=static_cast<std::uint32_t>(band)<<16;
        for(unsigned bit=0;bit<16;++bit){
            seed=1664525u*seed+1013904223u;const auto a=(seed>>8)%visual_dimensions;
            seed=1664525u*seed+1013904223u;const auto b=(seed>>8)%visual_dimensions;
            if(v[a]>v[b])key|=1u<<bit;
        }
        out[band]=key;
    }
    return out;
}
struct Anchor {std::size_t i{},j{};EditSpatial mode{};double score{};std::array<double,9> transform{};};
inline constexpr std::size_t edit_anchor_limit=65536;
inline constexpr std::size_t edit_max_step=4096;
inline constexpr std::size_t edit_max_joint_step=16;
inline constexpr std::size_t no_slot=std::numeric_limits<std::size_t>::max();
struct PathObjective {std::size_t count{},segments{};std::uint64_t score{};};
struct State {
    PathObjective objective{};
    std::size_t prev=no_slot;
    bool valid{},start{},ambiguous{};
};
inline bool equal_objective(PathObjective a,PathObjective b){
    return a.count==b.count&&a.segments==b.segments&&a.score==b.score;
}
inline bool prefer(PathObjective a,PathObjective b){
    if(a.count!=b.count)return a.count>b.count;
    if(a.score!=b.score)return a.score>b.score;
    return a.segments<b.segments;
}
inline void update(State& dest,const State& s){
    if(!dest.valid||prefer(s.objective,dest.objective)){dest=s;return;}
    if(equal_objective(s.objective,dest.objective))
        dest.ambiguous=dest.ambiguous||s.ambiguous||s.prev!=dest.prev||s.start!=dest.start;
}
// Dynamic programming over the entire sparse anchor DAG. An open segment
// retains minimum-length and motion states. A new segment starts from the
// optimal completed prefix, so no best-ending-chain candidate is discarded
// solely because its interval conflicts with a different selected segment.
inline void optimize(const VideoObservation& a,const VideoObservation& b,std::vector<Anchor>& anchors,
    EditReview& out,std::size_t transition_budget,std::stop_token stop,std::vector<Anchor>* selected=nullptr){
    const auto n=a.samples.size(),m=b.samples.size();
    for(const auto& x:anchors)if(x.i>=n||x.j>=m||!std::isfinite(x.score)||x.score<0||x.score>1)
        throw std::invalid_argument("Invalid edit anchor");
    std::sort(anchors.begin(),anchors.end(),[](const auto& x,const auto& y){
        return std::tie(x.j,x.i,x.mode)<std::tie(y.j,y.i,y.mode);
    });
    anchors.erase(std::unique(anchors.begin(),anchors.end(),[](const auto& x,const auto& y){
        return x.i==y.i&&x.j==y.j&&x.mode==y.mode;
    }),anchors.end());
    out.anchors=anchors.size();
    std::vector<std::vector<std::size_t>> rows(m),cols(n);
    for(std::size_t k=0;k<anchors.size();++k){rows[anchors[k].j].push_back(k);cols[anchors[k].i].push_back(k);}
    // Independently verified unit-cadence flanks distinguish a hard edit
    // from a sustained rate change. Edges are defined before optimization.
    const auto has_anchor=[&](std::size_t i,std::size_t j,EditSpatial mode){
        if(i>=n||j>=m)return false;
        const auto key=std::pair{i,mode};
        const auto& ids=rows[j];
        const auto it=std::lower_bound(ids.begin(),ids.end(),key,[&](std::size_t id,const auto& value){
            return std::pair{anchors[id].i,anchors[id].mode}<value;
        });
        return it!=ids.end()&&anchors[*it].i==i&&anchors[*it].mode==mode;
    };
    const auto unit_flank=[&](const Anchor& x,bool before,bool reverse){
        for(std::size_t k=1;k<=2;++k){
            const bool subtract_source=before!=reverse;
            if((before&&x.j<k)||(subtract_source&&x.i<k))return false;
            const auto i=subtract_source?x.i-k:x.i+k,j=before?x.j-k:x.j+k;
            if(!has_anchor(i,j,x.mode))return false;
        }
        return true;
    };
    std::vector<std::array<State,16>> states(anchors.size());
    const auto slot=[&](std::size_t k)->State&{return states[k/16][k%16];};
    const auto charge=[&](){if(out.transition_checks>=transition_budget){out.incomplete=true;return false;}++out.transition_checks;return true;};
    std::size_t completed=no_slot;
    bool prefix_ambiguous=false,exhausted=false;
    for(std::size_t j=0;j<m&&!exhausted;++j){
        if(stop.stop_requested())throw Cancelled{};
        const auto before=completed;
        const auto before_ambiguous=prefix_ambiguous;
        for(auto k:rows[j]){
            if(stop.stop_requested())throw Cancelled{};
            const auto& x=anchors[k];
            for(unsigned direction=0;direction<2&&!exhausted;++direction){
                const bool reverse=direction==1;
                const auto base=k*16+direction*8;
                State first;
                if(before!=no_slot)first.objective=slot(before).objective;
                ++first.objective.count;++first.objective.segments;first.objective.score+=static_cast<std::uint64_t>(std::llround(x.score*1000000));
                first.prev=before;first.start=true;first.valid=true;first.ambiguous=before_ambiguous;
                update(slot(base),first);
                const auto extend=[&](std::size_t q){
                    if(exhausted)return;
                    if(!charge()){exhausted=true;return;}
                    const auto& y=anchors[q];
                    if(x.mode!=y.mode||y.j>=x.j||(reverse?y.i<=x.i:y.i>=x.i))return;
                    const auto di=reverse?y.i-x.i:x.i-y.i,dj=x.j-y.j;
                    if(!((di==1&&dj<=edit_max_step)||(dj==1&&di<=edit_max_step)||(di<=edit_max_joint_step&&dj<=edit_max_joint_step)))return;
                    if((di>4*dj||dj>4*di)&&unit_flank(y,true,reverse)&&unit_flank(x,false,reverse))return;
                    const bool motion=compare_grids(a.samples[y.i].frame.grid,a.samples[x.i].frame.grid)<.995&&
                                      compare_grids(b.samples[y.j].frame.grid,b.samples[x.j].frame.grid)<.995;
                    for(unsigned s=0;s<8;++s){
                        const auto prev=q*16+direction*8+s;
                        const auto& prior=slot(prev);
                        if(!prior.valid)continue;
                        State next=prior;next.prev=prev;next.start=false;++next.objective.count;next.objective.score+=static_cast<std::uint64_t>(std::llround(x.score*1000000));
                        const auto length=std::min(3u,s/2+1);const bool varied=(s%2!=0)||motion;
                        update(slot(base+length*2+(varied?1u:0u)),next);
                    }
                };
                const auto row_visit=[&](std::size_t row,std::size_t max_step){
                    const auto lo=reverse?x.i+1:x.i>max_step?x.i-max_step:0;
                    const auto hi=reverse?std::min(n-1,x.i+max_step):x.i?x.i-1:0;
                    if(lo>hi||(!reverse&&!x.i))return;
                    const auto& ids=rows[row];
                    auto it=std::lower_bound(ids.begin(),ids.end(),lo,[&](std::size_t id,std::size_t v){return anchors[id].i<v;});
                    for(;it!=ids.end()&&anchors[*it].i<=hi&&!exhausted;++it)extend(*it);
                };
                if(j)row_visit(j-1,edit_max_step);
                if(j>=2&&((reverse&&x.i+1<n)||(!reverse&&x.i))){
                    const auto& ids=cols[reverse?x.i+1:x.i-1];
                    const auto lo=j>edit_max_step?j-edit_max_step:0;
                    auto it=std::lower_bound(ids.begin(),ids.end(),lo,[&](std::size_t id,std::size_t v){return anchors[id].j<v;});
                    for(;it!=ids.end()&&anchors[*it].j<=j-2&&!exhausted;++it)extend(*it);
                }
                for(std::size_t dj=2;dj<=edit_max_joint_step&&dj<=j&&!exhausted;++dj)row_visit(j-dj,edit_max_joint_step);
            }
            if(exhausted)break;
        }
        if(exhausted)break; // never publish an incompletely optimized row
        for(auto k:rows[j])for(unsigned direction=0;direction<2;++direction){
            const auto id=k*16+direction*8+7;
            const auto& candidate=slot(id);
            if(!candidate.valid)continue;
            if(completed==no_slot||prefer(candidate.objective,slot(completed).objective)){
                completed=id;prefix_ambiguous=candidate.ambiguous;
            }else if(equal_objective(candidate.objective,slot(completed).objective))
                prefix_ambiguous=prefix_ambiguous||candidate.ambiguous||id!=completed;
        }
    }
    out.ambiguous=prefix_ambiguous;
    std::vector<std::size_t> path;
    for(auto k=completed;k!=no_slot;k=slot(k).prev)path.push_back(k);
    std::reverse(path.begin(),path.end());
    std::vector<bool> sv(n),tv(m),si(n),ti(m);
    double sum{};
    const auto finish=[&](){
        if(out.segments.empty())return;
        auto& s=out.segments.back();
        s.mean_similarity=sum/static_cast<double>(s.matched);
        s.speed_ratio=static_cast<double>(s.source_last-s.source_first)*a.period_ms/
                      (static_cast<double>(s.target_last-s.target_first)*b.period_ms);
        for(auto i=s.source_first;i<=s.source_last;++i)si[i]=true;
        for(auto j=s.target_first;j<=s.target_last;++j)ti[j]=true;
    };
    for(auto id:path){
        const auto& x=anchors[id/16];const bool reverse=id%16>=8;
        if(selected)selected->push_back(x);
        if(slot(id).start){
            finish();sum=0;
            out.segments.push_back({x.i,x.i,x.j,x.j,0,0,0,x.mode,reverse,x.transform,0});
        }
        auto& s=out.segments.back();
        s.source_first=std::min(s.source_first,x.i);s.source_last=std::max(s.source_last,x.i);
        s.target_last=x.j;++s.matched;sum+=x.score;sv[x.i]=true;tv[x.j]=true;
        if(x.mode>=EditSpatial::registered_crop)++s.geometric_anchors;
    }
    finish();
    const auto fraction=[](const auto& v){return static_cast<double>(std::count(v.begin(),v.end(),true))/static_cast<double>(v.size());};
    out.source_verified_coverage=fraction(sv);out.target_verified_coverage=fraction(tv);
    out.source_interval_coverage=fraction(si);out.target_interval_coverage=fraction(ti);
    out.candidates=out.anchors; // compatibility: now counts sparse verified anchors
}
}
namespace edit_detail {
inline void geometry_anchors(const VideoObservation& a,const VideoObservation& b,std::vector<Anchor>& anchors,
    EditReview& out,std::size_t pair_budget,std::stop_token stop,std::size_t geometry_budget){
    using namespace edit_geometry;
    out.geometry_approximate=true;
    out.source_native_geometry_samples=static_cast<std::size_t>(std::count_if(a.samples.begin(),a.samples.end(),[](const auto& s){return s.geometry.has_value();}));
    out.target_native_geometry_samples=static_cast<std::size_t>(std::count_if(b.samples.begin(),b.samples.end(),[](const auto& s){return s.geometry.has_value();}));
    // Protect memory and CPU independently from the ordinary anchor budget.
    const auto fail=[&](){out.geometry_incomplete=true;out.incomplete=true;};
    if(out.incomplete){out.geometry_incomplete=true;return;}
    if(!geometry_budget){fail();return;}
    const auto posting_limit=std::min<std::size_t>(2097152,pair_budget*16);
    const bool dense=a.samples.size()<=16384/b.samples.size();
    GeoIndex index;
    if(!dense){
        if(!index_source(a,index,posting_limit,stop)){fail();return;}
        out.geometry_postings=index.posting_count;
    }
    std::set<std::pair<std::size_t,std::size_t>> known;
    for(const auto& x:anchors)known.emplace(x.i,x.j);
    const auto limit=std::min(geometry_budget,pair_budget/8);
    const auto seed_limit=std::min<std::size_t>(16384,pair_budget/8);
    std::size_t work{};
    struct Hypothesis {
        std::size_t i{};
        std::vector<DirectFit> seeds;
    };
    for(std::size_t j=0;j<b.samples.size();++j){
        if(stop.stop_requested())throw Cancelled{};
        if(!b.samples[j].has_detail)continue;
        const auto fb=features(b.samples[j],stop);
        std::vector<std::pair<std::size_t,unsigned>> proposed;
        if(dense){
            for(std::size_t i=0;i<a.samples.size();++i)
                if(a.samples[i].has_detail&&!known.contains({i,j}))proposed.emplace_back(i,0);
        }else{
            std::map<std::size_t,GeoVote> votes;
            const auto visit=[&](std::uint32_t key,unsigned id,bool tile){
                const auto it=index.postings.find(key);if(it==index.postings.end())return true;
                for(auto i:it->second){
                    if(++work>pair_budget*32)return false;
                    if(known.contains({i,j}))continue;
                    auto& v=votes[i];
                    if(tile)v.tiles|=1u<<id;
                    else v.points|=std::uint64_t{1}<<(id%64);
                }
                return true;
            };
            for(unsigned t=0;t<16;++t)if(auto key=tile_key(b.samples[j].detail,t))
                if(!visit(*key,t,true)){fail();return;}
            for(std::size_t k=0;k<fb.points.size();++k)for(auto key:local_keys(fb.points[k]))
                if(!visit(key,static_cast<unsigned>(k),false)){fail();return;}
            for(const auto& [i,v]:votes)
                if(std::popcount(v.tiles)>=3||std::popcount(v.points)>=2)
                    proposed.emplace_back(i,static_cast<unsigned>(std::popcount(v.tiles)+2*std::popcount(v.points)));
            std::sort(proposed.begin(),proposed.end(),[](const auto& x,const auto& y){
                return x.second!=y.second?x.second>y.second:x.first<y.first;
            });
            // Declared approximate retrieval width, not budget exhaustion.
            if(proposed.size()>128){out.geometry_shortlist_pruned+=proposed.size()-128;proposed.resize(128);}
        }
        std::vector<Hypothesis> ranked;
        for(const auto& proposal:proposed){
            const auto i=proposal.first;
            if(out.geometry_seed_checks>=seed_limit){fail();return;}
            ++out.geometry_seed_checks;
            const auto& x=a.samples[i];const auto& y=b.samples[j];
            // Identity/overlay uses the original unsmoothed validator.
            const auto overlay=verify_warp(x.detail,y.detail,identity);
            if(overlay.verified){
                if(anchors.size()>=edit_anchor_limit){fail();return;}
                anchors.push_back({i,j,EditSpatial::robust_overlay,overlay.score,identity});continue;
            }
            auto seeds=direct_seeds(x.detail,y.detail,stop);
            if(!seeds.empty())ranked.push_back({i,std::move(seeds)});
        }
        std::sort(ranked.begin(),ranked.end(),[](const auto& x,const auto& y){
            const auto a_loss=x.seeds.front().loss,b_loss=y.seeds.front().loss;
            return a_loss!=b_loss?a_loss<b_loss:x.i<y.i;
        });
        if(ranked.size()>12){out.geometry_shortlist_pruned+=ranked.size()-12;ranked.resize(12);}
        for(const auto& candidate:ranked){
            if(out.geometry_checks>=limit||anchors.size()>=edit_anchor_limit){fail();return;}
            ++out.geometry_checks;
            const auto& x=a.samples[candidate.i];const auto& y=b.samples[j];
            auto match=direct_register(x.detail,y.detail,candidate.seeds,stop);
            if(!match){
                const auto fa=dense?features(x,stop):index.local[candidate.i];
                match=verify_pair(x,y,fa,fb,false,true,stop);
            }
            if(match)anchors.push_back({candidate.i,j,static_cast<EditSpatial>(match->mode),match->score,match->transform});
        }
    }
}
}
inline EditReview review_edits(const VideoObservation& a,const VideoObservation& b,
    std::size_t pair_budget=262144,std::size_t transition_budget=8388608,std::stop_token stop={},std::size_t geometry_budget=1024){
    using namespace edit_detail;
    review_detail::validate(a);review_detail::validate(b);
    if(pair_budget>1048576||transition_budget>33554432||geometry_budget>4096)throw std::invalid_argument("Edit review budget");
    EditReview out;const auto n=a.samples.size(),m=b.samples.size();
    if(n<4||m<4)return out;
    // Four anchors require at least three transitions. Avoid costly geometry
    // retrieval when no segment can possibly satisfy the supplied budget.
    if(pair_budget<7||transition_budget<3){out.incomplete=true;return out;}
    const bool dense=n<=16384/m&&n*m<=pair_budget/7;
    out.approximate_retrieval=!dense;
    std::vector<Anchor> anchors;
    std::set<std::pair<std::size_t,std::size_t>> full_matches;
    for(unsigned mode_index=0;mode_index<7&&!out.incomplete;++mode_index){
        const auto mode=static_cast<EditSpatial>(mode_index);
        const auto check=[&](std::size_t i,std::size_t j){
            if(stop.stop_requested())throw Cancelled{};
            if(out.pair_checks>=pair_budget){out.incomplete=true;return;}
            ++out.pair_checks;
            const auto& x=a.samples[i];const auto& y=b.samples[j];
            if(!x.has_detail||!y.has_detail)return;
            if(mode!=EditSpatial::full&&full_matches.contains({i,j}))return;
            const auto coarse=rgb_score(x.frame.grid,y.frame.grid,mode);
            if(coarse<.97)return;
            const auto d=fine(x.detail,y.detail,mode);
            if(d.informative&&d.luma_similarity>=.94&&d.gradient_cosine>=.85){
                if(anchors.size()>=edit_anchor_limit){out.incomplete=true;return;}
                anchors.push_back({i,j,mode,(coarse+d.luma_similarity)*.5});
                if(mode==EditSpatial::full)full_matches.emplace(i,j);
            }
        };
        if(dense||(mode==EditSpatial::full&&n<=pair_budget/7/m)){
            for(std::size_t j=0;j<m&&!out.incomplete;++j)for(std::size_t i=0;i<n&&!out.incomplete;++i)check(i,j);
            continue;
        }
        std::unordered_map<std::uint32_t,std::vector<std::size_t>> index;
        for(std::size_t i=0;i<n;++i){
            if(stop.stop_requested())throw Cancelled{};
            for(auto key:rank_keys(retrieval_vector(a.samples[i].frame.grid,mode,true)))index[key].push_back(i);
        }
        std::vector<std::size_t> seen(n,no_slot);
        for(std::size_t j=0;j<m&&!out.incomplete;++j){
            if(stop.stop_requested())throw Cancelled{};
            for(auto key:rank_keys(retrieval_vector(b.samples[j].frame.grid,mode,false))){
                const auto it=index.find(key);if(it==index.end())continue;
                for(auto i:it->second){
                    if(out.retrieval_work>=pair_budget*32){out.incomplete=true;break;}
                    ++out.retrieval_work;
                    if(seen[i]==j)continue;
                    seen[i]=j;check(i,j);
                    if(out.incomplete)break;
                }
                if(out.incomplete)break;
            }
        }
    }
    std::vector<Anchor> selected;
    // Prefer independently verified whole-frame evidence to masked or warped
    // subregions when it already covers every target anchor. Explicitly
    // record that geometric alternatives were not exhaustively searched.
    std::vector<Anchor> whole;
    for(const auto& x:anchors)if(x.mode<=EditSpatial::rotate270)whole.push_back(x);
    bool solved=false;
    if(!out.incomplete&&whole.size()>=m){
        EditReview preliminary;
        optimize(a,b,whole,preliminary,transition_budget/3,stop,&selected);
        out.transition_checks=preliminary.transition_checks;
        if(!preliminary.incomplete&&preliminary.target_verified_coverage==1.){
            anchors=std::move(whole);
            out.segments=std::move(preliminary.segments);
            out.anchors=preliminary.anchors;out.candidates=preliminary.candidates;
            out.source_verified_coverage=preliminary.source_verified_coverage;
            out.target_verified_coverage=preliminary.target_verified_coverage;
            out.source_interval_coverage=preliminary.source_interval_coverage;
            out.target_interval_coverage=preliminary.target_interval_coverage;
            out.ambiguous=preliminary.ambiguous;
            out.geometry_skipped_full_coverage=true;out.geometry_approximate=true;
            out.source_native_geometry_samples=static_cast<std::size_t>(std::count_if(a.samples.begin(),a.samples.end(),[](const auto& s){return s.geometry.has_value();}));
            out.target_native_geometry_samples=static_cast<std::size_t>(std::count_if(b.samples.begin(),b.samples.end(),[](const auto& s){return s.geometry.has_value();}));
            solved=true;
        }else selected.clear();
    }
    if(!solved){
        geometry_anchors(a,b,anchors,out,pair_budget,stop,geometry_budget);
        EditReview optimized;
        optimize(a,b,anchors,optimized,transition_budget-out.transition_checks,stop,&selected);
        out.transition_checks+=optimized.transition_checks;
        out.incomplete=out.incomplete||optimized.incomplete;
        out.segments=std::move(optimized.segments);
        out.anchors=optimized.anchors;out.candidates=optimized.candidates;
        out.source_verified_coverage=optimized.source_verified_coverage;
        out.target_verified_coverage=optimized.target_verified_coverage;
        out.source_interval_coverage=optimized.source_interval_coverage;
        out.target_interval_coverage=optimized.target_interval_coverage;
        out.ambiguous=optimized.ambiguous;
    }
    // Verify near-equivalent source alternatives against the same target positions.
    // A different spatial label on the same source instant is not an alternative source.
    if(!out.incomplete&&!selected.empty()){
        std::vector<const Anchor*> by_target(m,nullptr);
        for(const auto& x:selected)by_target[x.j]=&x;
        std::vector<Anchor> alternatives;
        for(const auto& x:anchors)if(const auto* y=by_target[x.j]){
            const auto delta=x.i>y->i?x.i-y->i:y->i-x.i;
            if(delta>2&&x.score+.015>=y->score)alternatives.push_back(x);
        }
        if(!alternatives.empty()){
            EditReview alternative;
            optimize(a,b,alternatives,alternative,transition_budget-out.transition_checks,stop);
            out.transition_checks+=alternative.transition_checks;
            out.alternative_incomplete=alternative.incomplete;
            out.incomplete=out.incomplete||alternative.incomplete;
            for(const auto& segment:alternative.segments)out.alternative_matched+=segment.matched;
            out.alternative_coverage_ratio=static_cast<double>(out.alternative_matched)/static_cast<double>(selected.size());
            out.source_ambiguous=out.alternative_coverage_ratio>=.8;
            out.ambiguous=out.ambiguous||out.source_ambiguous;
        }
    }
    return out;
}
}
