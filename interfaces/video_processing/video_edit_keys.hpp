#pragma once
#include "video_processing/edit_review.hpp"
namespace media {
// Independent candidate keys for library retrieval. Fixed geometry and
// local/tile descriptor channels have disjoint namespaces. A shared key
// never establishes copy identity; it only schedules isolated review.
inline std::vector<std::uint32_t> video_edit_keys(const VideoSample& sample,std::stop_token stop={}){
    std::vector<std::uint32_t> keys;
    if(!sample.has_detail)return keys;
    if(review_detail::textured(sample.frame.grid)){
        for(unsigned turn=0;turn<4;++turn)
            for(auto key:edit_detail::rank_keys(edit_detail::retrieval_vector(sample.frame.grid,static_cast<EditSpatial>(turn),false)))
                keys.push_back(key|0x10000000u);
        for(auto mode:{EditSpatial::source_center,EditSpatial::target_center})
            for(auto key:edit_detail::rank_keys(edit_detail::retrieval_vector(sample.frame.grid,mode,true)))
                keys.push_back(key|0x20000000u);
    }
    for(unsigned t=0;t<16;++t)if(auto key=edit_geometry::tile_key(sample.detail,t))keys.push_back(*key|0x30000000u);
    const auto local=edit_geometry::features(sample,stop);
    for(const auto& p:local.points)for(auto key:edit_geometry::local_keys(p))keys.push_back(key);
    std::sort(keys.begin(),keys.end());keys.erase(std::unique(keys.begin(),keys.end()),keys.end());
    return keys;
}
}
