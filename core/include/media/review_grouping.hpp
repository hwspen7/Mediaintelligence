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
#include "media/file_reader.hpp"
namespace media {
// Pair evidence is not transitive. A group is a deterministic disjoint
// clique of directly verified candidate edges, not a connected component.
struct ReviewEdge {std::size_t left{},right{};double score{};};
inline std::vector<std::vector<std::size_t>> review_cliques(std::size_t count,
    std::span<const ReviewEdge> edges,std::stop_token stop={}){
    if(count>20000||edges.size()>65536)throw std::invalid_argument("Review grouping budget");
    std::set<std::pair<std::size_t,std::size_t>> direct;
    std::vector<std::vector<std::size_t>> neighbors(count);
    for(const auto& edge:edges){
        if(stop.stop_requested())throw Cancelled{};
        if(edge.left>=edge.right||edge.right>=count||!std::isfinite(edge.score)||
           edge.score<0||edge.score>1||!direct.emplace(edge.left,edge.right).second)
            throw std::invalid_argument("Invalid or duplicate review edge");
        neighbors[edge.left].push_back(edge.right);
    }
    std::vector<bool> used(count);
    std::vector<std::vector<std::size_t>> groups;
    for(std::size_t i=0;i<count;++i){
        if(stop.stop_requested())throw Cancelled{};
        if(used[i])continue;
        auto& candidates=neighbors[i];
        std::sort(candidates.begin(),candidates.end());
        std::vector<std::size_t> group{i};
        for(const auto j:candidates){
            if(stop.stop_requested())throw Cancelled{};
            if(used[j]||group.size()>=256)continue;
            if(std::ranges::all_of(group,[&](std::size_t member){return direct.contains({member,j});}))
                group.push_back(j);
        }
        if(group.size()>1){
            for(auto member:group)used[member]=true;
            groups.push_back(std::move(group));
        }
    }
    return groups;
}
}
