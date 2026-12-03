#pragma once
#include "video_processing/video_review.hpp"
#include <set>
namespace media {
// A second retrieval channel reduces the influence of repeated frames in a
// single video. Keep uniform timeline coverage and add high-change anchors.
// This does not replace dense temporal verification.
inline std::vector<std::size_t> select_video_anchors(const VideoObservation& video,std::size_t limit=64){
    review_detail::validate(video);
    if(limit<2||limit>128)throw std::invalid_argument("Invalid video anchor budget");
    const auto n=video.samples.size();
    if(n<=limit){
        std::vector<std::size_t> all;
        for(std::size_t i=0;i<n;++i)all.push_back(i);
        return all;
    }
    const auto uniform=std::max<std::size_t>(2,limit/2);
    std::set<std::size_t> selected;
    for(std::size_t i=0;i<uniform;++i)selected.insert(i*(n-1)/(uniform-1));
    std::vector<std::pair<double,std::size_t>> changes;
    for(std::size_t i=1;i<n;++i){
        const auto& g=video.samples[i].frame.grid;
        const auto difference=1-compare_grids(video.samples[i-1].frame.grid,g);
        if(difference>.005&&review_detail::textured(g))changes.emplace_back(difference,i);
    }
    std::sort(changes.begin(),changes.end(),[](const auto& a,const auto& b){
        return a.first!=b.first?a.first>b.first:a.second<b.second;
    });
    for(const auto& entry:changes){
        if(selected.size()>=limit)break;
        const auto i=entry.second;
        const auto next=selected.lower_bound(i);
        if(next!=selected.end()&&*next-i<=1)continue;
        if(next!=selected.begin()&&i-*std::prev(next)<=1)continue;
        selected.insert(i);
    }
    return {selected.begin(),selected.end()};
}
// Repeat the central four-by-four area bins into an eight-by-eight query.
// It is only an ANN retrieval hypothesis, not an upscaled pixel observation.
inline VisualGrid center_video_query(const VisualGrid& input){
    static_cast<void>(compare_grids(input,input));
    auto out=input;
    for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)for(unsigned c=0;c<3;++c)
        out.values[(y*8+x)*3+c]=input.values[((y/2+2)*8+x/2+2)*3+c];
    return out;
}
inline bool full_video_support(const VideoReview& review,std::size_t left_count,std::size_t right_count){
    if(review.search_incomplete||review.right_period()!=review.period_ms||!left_count||!right_count||review.segments.size()!=1||review.left_coverage<.95||review.right_coverage<.95)
        return false;
    const auto& s=review.segments.front();
    if(s.mode!=VideoSpatialMode::full||s.left_last>=left_count||s.right_last>=right_count||
       s.left_last<s.left_first||s.right_last<s.right_first)return false;
    const auto shorter=std::min(left_count,right_count);
    // Prevent interval coverage alone from promoting sparsely matched clips.
    return s.matched<=shorter&&static_cast<double>(s.matched)/static_cast<double>(shorter)>=.90;
}
}
