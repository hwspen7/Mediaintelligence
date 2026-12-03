#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <stop_token>
#include "storage_engine/file_reader.hpp"
namespace media {
// Non-transitive, score-priority disjoint clique grouping. A merge requires
// direct evidence for every cross pair; a strong edge is processed before
// weaker alternatives, with stable ordinal tie breaks.
struct ReviewEdge {std::size_t left{},right{};double score{};};
inline std::vector<std::vector<std::size_t>> review_cliques(std::size_t count,
    std::span<const ReviewEdge> edges,std::stop_token stop={}){
    if(count>20000||edges.size()>65536)throw std::invalid_argument("Review grouping budget");
    std::set<std::pair<std::size_t,std::size_t>> direct;
    std::vector<ReviewEdge> ordered;
    ordered.reserve(edges.size());
    for(const auto& edge:edges){
        if(stop.stop_requested())throw Cancelled{};
        if(edge.left>=edge.right||edge.right>=count||!std::isfinite(edge.score)||
           edge.score<0||edge.score>1||!direct.emplace(edge.left,edge.right).second)
            throw std::invalid_argument("Invalid or duplicate review edge");
        ordered.push_back(edge);
    }
    std::sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){
        if(a.score!=b.score)return a.score>b.score;
        if(a.left!=b.left)return a.left<b.left;
        return a.right<b.right;
    });
    std::vector<std::size_t> owner(count);
    std::vector<std::vector<std::size_t>> groups(count);
    for(std::size_t i=0;i<count;++i){owner[i]=i;groups[i].push_back(i);}
    std::size_t checks{};
    for(const auto& e:ordered){
        if(stop.stop_requested())throw Cancelled{};
        auto a=owner[e.left],b=owner[e.right];
        if(a==b||groups[a].size()+groups[b].size()>256)continue;
        if(groups[a].size()<groups[b].size()||
            (groups[a].size()==groups[b].size()&&a>b))std::swap(a,b);
        bool complete=true;
        for(auto i:groups[a]){
            for(auto j:groups[b]){
                if(++checks>16000000)throw std::runtime_error("Review grouping cross-check budget exceeded");
                if(stop.stop_requested())throw Cancelled{};
                if(!direct.contains({std::min(i,j),std::max(i,j)})){complete=false;break;}
            }
            if(!complete)break;
        }
        if(!complete)continue;
        for(auto j:groups[b]){owner[j]=a;groups[a].push_back(j);}
        groups[b].clear();
    }
    std::vector<std::vector<std::size_t>> result;
    for(auto& g:groups)if(g.size()>1){
        std::sort(g.begin(),g.end());
        result.push_back(std::move(g));
    }
    std::sort(result.begin(),result.end());
    return result;
}
}
