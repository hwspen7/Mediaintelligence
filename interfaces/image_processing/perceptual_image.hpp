#pragma once
#include "image_processing/image_detail.hpp"
#include <bit>
#include <numbers>
namespace media {
struct PerceptualImage {
    std::array<std::uint64_t,4> phash{},dhash{};
    bool informative{};
};
namespace perceptual_detail {
inline double pixel(const ImageDetail& d,unsigned x,unsigned y,unsigned turn){
    constexpr auto n=detail_side-1;
    switch(turn){
        case 1:return d.luma[(n-x)*detail_side+y];
        case 2:return d.luma[(n-y)*detail_side+n-x];
        case 3:return d.luma[x*detail_side+n-y];
        default:return d.luma[y*detail_side+x];
    }
}
inline void validate(const ImageDetail& d){
    for(auto v:d.luma)if(!std::isfinite(v)||v<0||v>1)
        throw std::invalid_argument("Invalid perceptual luminance");
}
inline const auto& dct_basis(){
    static const auto basis=[]{
        std::array<std::array<double,detail_side>,8> b{};
        for(unsigned k=0;k<8;++k)for(unsigned x=0;x<detail_side;++x)
            b[k][x]=std::cos(std::numbers::pi*(static_cast<double>(x)+.5)*k/detail_side);
        return b;
    }();
    return basis;
}
}
inline PerceptualImage perceptual_image(const ImageDetail& d){
    using namespace perceptual_detail;
    validate(d);
    PerceptualImage result;
    double sum{},square{};
    for(double v:d.luma){sum+=v;square+=v*v;}
    constexpr double n=detail_side*detail_side;
    result.informative=square/n-(sum/n)*(sum/n)>.0004;
    if(!result.informative)return result;
    const auto& basis=dct_basis();
    for(unsigned turn=0;turn<4;++turn){
        std::array<std::array<double,detail_side>,8> horizontal{};
        for(unsigned k=0;k<8;++k)for(unsigned y=0;y<detail_side;++y)
            for(unsigned x=0;x<detail_side;++x)horizontal[k][y]+=pixel(d,x,y,turn)*basis[k][x];
        std::array<double,63> ac{};
        unsigned pos{};
        for(unsigned v=0;v<8;++v)for(unsigned u=0;u<8;++u){
            if(!u&&!v)continue;
            double coeff{};
            for(unsigned y=0;y<detail_side;++y)coeff+=horizontal[u][y]*basis[v][y];
            ac[pos++]=coeff;
        }
        auto ordered=ac;
        std::nth_element(ordered.begin(),ordered.begin()+31,ordered.end());
        const auto median=ordered[31];
        for(unsigned i=0;i<63;++i)if(ac[i]>median+1e-9)result.phash[turn]|=std::uint64_t{1}<<i;
        // 9x8 area bins; adjacent horizontal differences, not one pixel sample.
        std::array<double,72> bins{};
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<9;++x){
            const auto x0=x*detail_side/9,x1=(x+1)*detail_side/9;
            double total{};
            for(unsigned yy=y*4;yy<(y+1)*4;++yy)for(unsigned xx=x0;xx<x1;++xx)total+=pixel(d,xx,yy,turn);
            bins[y*9+x]=total/static_cast<double>((x1-x0)*4);
        }
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)
            if(bins[y*9+x+1]>bins[y*9+x]+1e-7)result.dhash[turn]|=std::uint64_t{1}<<(y*8+x);
    }
    return result;
}
struct HashEvidence {unsigned p_distance=63,d_distance=64,turn{};bool informative{};};
inline HashEvidence compare_perceptual(const PerceptualImage& a,const PerceptualImage& b){
    HashEvidence best;
    if(!a.informative||!b.informative)return best;
    best.informative=true;
    unsigned minimum=128;
    for(unsigned t=0;t<4;++t){
        const auto p=static_cast<unsigned>(std::popcount(a.phash[0]^b.phash[t]));
        const auto d=static_cast<unsigned>(std::popcount(a.dhash[0]^b.dhash[t]));
        if(p+d<minimum){minimum=p+d;best={p,d,t,true};}
    }
    return best;
}
// 127 signed components. Cosine ranking is monotone in combined Hamming
// distance; exact Hamming reranking still required.
inline std::vector<float> hash_vector(const PerceptualImage& h,unsigned turn){
    if(!h.informative||turn>3)throw std::invalid_argument("Invalid hash query");
    std::vector<float> out;out.reserve(127);
    for(unsigned i=0;i<63;++i)out.push_back((h.phash[turn]>>i)&1u?1.f:-1.f);
    for(unsigned i=0;i<64;++i)out.push_back((h.dhash[turn]>>i)&1u?1.f:-1.f);
    return out;
}
}
