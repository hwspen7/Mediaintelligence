#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>
namespace media {
struct HevcSpsColor {
    unsigned depth{},primaries{},transfer{},matrix{};
    std::optional<bool> full_range;
};
namespace hevc_detail {
class Bits {
    std::vector<std::byte> data_;
    std::size_t pos_{};
public:
    explicit Bits(std::span<const std::byte> nal){
        if(nal.size()<3||nal.size()>65535||(std::to_integer<unsigned>(nal[0])&0x80u)||
            ((std::to_integer<unsigned>(nal[0])>>1)&63u)!=33u||
            !(std::to_integer<unsigned>(nal[1])&7u))throw std::invalid_argument("Invalid HEVC SPS NAL");
        unsigned zeros{};
        for(auto b:nal.subspan(2)){
            const auto v=std::to_integer<unsigned>(b);
            if(zeros>=2&&v==3){zeros=0;continue;}
            data_.push_back(b);zeros=v==0?zeros+1:0;
        }
    }
    unsigned get(unsigned n){
        if(n>32||n>data_.size()*8-pos_)throw std::invalid_argument("Truncated HEVC SPS");
        unsigned v{};
        for(unsigned i=0;i<n;++i,++pos_)v=(v<<1)|((std::to_integer<unsigned>(data_[pos_/8])>>(7-pos_%8))&1u);
        return v;
    }
    bool flag(){return get(1)!=0;}
    void skip(unsigned n){while(n){const auto count=n>32?32u:n;static_cast<void>(get(count));n-=count;}}
    unsigned ue(unsigned maximum=0x7fffffffu){
        unsigned zeros{};
        while(!flag())if(++zeros>30)throw std::invalid_argument("HEVC Exp-Golomb budget");
        const auto v=(1u<<zeros)-1u+get(zeros);
        if(v>maximum)throw std::invalid_argument("HEVC SPS field exceeds policy");
        return v;
    }
};
}
inline HevcSpsColor parse_hevc_sps_color(std::span<const std::byte> nal){
    hevc_detail::Bits b(nal);
    b.skip(4);const auto layers=b.get(3);if(layers>6)throw std::invalid_argument("Invalid HEVC layers");
    b.skip(1+96);
    bool profile[7]{},level[7]{};
    for(unsigned i=0;i<layers;++i){profile[i]=b.flag();level[i]=b.flag();}
    if(layers)b.skip(2*(8-layers));
    for(unsigned i=0;i<layers;++i){if(profile[i])b.skip(88);if(level[i])b.skip(8);}
    static_cast<void>(b.ue(15));
    const auto chroma=b.ue(3);if(chroma==3)b.skip(1);
    static_cast<void>(b.ue(65535));static_cast<void>(b.ue(65535));
    if(b.flag())for(unsigned i=0;i<4;++i)static_cast<void>(b.ue());
    const auto depth=8u+b.ue(8),chroma_depth=8u+b.ue(8);
    if(depth!=chroma_depth||(depth!=8&&depth!=10)||chroma!=1)throw std::invalid_argument("Unsupported HEVC SPS pixel format");
    const auto poc=4u+b.ue(12);
    const auto all_layers=b.flag();
    for(unsigned i=all_layers?0u:layers;i<=layers;++i)
        for(unsigned j=0;j<3;++j)static_cast<void>(b.ue());
    for(unsigned i=0;i<6;++i)static_cast<void>(b.ue());
    if(b.flag()&&b.flag()){
        for(unsigned size=0;size<4;++size)for(unsigned matrix=0;matrix<6;matrix+=size==3?3u:1u){
            if(!b.flag()){static_cast<void>(b.ue());continue;}
            if(size>1)static_cast<void>(b.ue());
            const auto count=size==0?16u:64u;
            for(unsigned j=0;j<count;++j)static_cast<void>(b.ue());
        }
    }
    b.skip(2);
    if(b.flag()){b.skip(8);static_cast<void>(b.ue());static_cast<void>(b.ue());b.skip(1);}
    const auto sets=b.ue(64);
    unsigned deltas[64]{};
    for(unsigned i=0;i<sets;++i){
        if(i&&b.flag()){
            b.skip(1);static_cast<void>(b.ue());
            for(unsigned j=0;j<=deltas[i-1];++j)if(b.flag()||b.flag())++deltas[i];
        }else{
            const auto negative=b.ue(64),positive=b.ue(64);
            deltas[i]=negative+positive;
            if(deltas[i]>64)throw std::invalid_argument("HEVC reference picture budget");
            for(unsigned j=0;j<deltas[i];++j){static_cast<void>(b.ue());b.skip(1);}
        }
        if(deltas[i]>64)throw std::invalid_argument("HEVC reference picture budget");
    }
    if(b.flag()){const auto count=b.ue(32);for(unsigned i=0;i<count;++i)b.skip(poc+1);}
    b.skip(2);
    HevcSpsColor color;color.depth=depth;
    if(!b.flag())return color;
    if(b.flag()&&b.get(8)==255)b.skip(32);
    if(b.flag())b.skip(1);
    if(b.flag()){
        b.skip(3);color.full_range=b.flag();
        if(b.flag()){color.primaries=b.get(8);color.transfer=b.get(8);color.matrix=b.get(8);}
    }
    return color;
}
}
