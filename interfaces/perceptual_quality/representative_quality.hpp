#pragma once
#include "image_processing/image_detail.hpp"
#include <algorithm>
#include <tuple>
namespace media {
struct ReviewQuality {
    std::uint64_t pixels{},bytes{};
    double detail_energy{};
    bool decoded{};
};
inline ReviewQuality image_quality(const ImageDetail& image,unsigned w,unsigned h,std::uint64_t bytes){
    if(!w||!h||w>8192||h>8192)throw std::invalid_argument("Invalid quality geometry");
    for(auto v:image.luma)if(!std::isfinite(v)||v<0||v>1)throw std::invalid_argument("Invalid quality luminance");
    double energy{};
    for(unsigned y=1;y<31;++y)for(unsigned x=1;x<31;++x){
        const auto i=y*32+x;
        const double lap=4.*image.luma[i]-image.luma[i-1]-image.luma[i+1]-image.luma[i-32]-image.luma[i+32];
        energy+=lap*lap;
    }
    return {static_cast<std::uint64_t>(w)*h,bytes,energy/900,true};
}
// Deterministic suggestion only. Resolution and normalized structural
// energy are proxies, not proof of photographic quality or provenance.
inline std::size_t choose_representative(std::span<const std::size_t> group,std::span<const ReviewQuality> qualities){
    if(group.empty())throw std::invalid_argument("Empty review group");
    auto best=group.front();
    const auto rank=[&](std::size_t i){
        if(i>=qualities.size())throw std::invalid_argument("Invalid representative member");
        const auto& q=qualities[i];
        if(!std::isfinite(q.detail_energy)||q.detail_energy<0)throw std::invalid_argument("Invalid quality energy");
        return std::tuple{q.decoded,q.pixels,q.detail_energy,q.bytes};
    };
    for(auto i:group)if(rank(i)>rank(best)||(rank(i)==rank(best)&&i<best))best=i;
    return best;
}
}
