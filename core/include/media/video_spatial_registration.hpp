#pragma once
#include "media/image_registration.hpp"
#include "media/projective_geometry.hpp"
#include "media/video_intelligence.hpp"
#include <bit>
#include <unordered_map>
namespace media {
namespace edit_geometry {
using H=projective_detail::H;
inline constexpr H identity{1,0,0,0,1,0,0,0,1};
struct WarpEvidence {double score{},overlap{},support{};bool verified{};};
// Sample only inside the actual thumbnail domain. No extrapolation or
// padding is allowed to create supporting evidence.
inline std::optional<double> sample(const ImageDetail& d,double u,double v){
    if(!std::isfinite(u)||!std::isfinite(v)||u<.5/32||v<.5/32||u>31.5/32||v>31.5/32)return {};
    const auto x=u*32-.5,y=v*32-.5;
    const auto i=static_cast<unsigned>(x),j=static_cast<unsigned>(y);
    const auto k=std::min(i+1,31u),l=std::min(j+1,31u);
    const auto p=x-i,q=y-j;
    return (1-q)*((1-p)*d.luma[j*32+i]+p*d.luma[j*32+k])+q*((1-p)*d.luma[l*32+i]+p*d.luma[l*32+k]);
}
inline WarpEvidence one_way(const ImageDetail& a,const ImageDetail& b,const H& h){
    WarpEvidence result;
    std::size_t valid{},good{},overlap{};double score{};
    unsigned quadrants{};
    // Independent photometric residual and signed gradient agreement
    // in distributed 4x4 tiles. An occluded tile can abstain, but a
    // tiny isolated patch or textureless match cannot pass.
    for(unsigned ty=0;ty<8;++ty)for(unsigned tx=0;tx<8;++tx){
        std::array<double,16> x{},y{};std::array<bool,16> mask{};
        double sx{},sy{},xx{},yy{},xy{};unsigned n{};
        for(unsigned v=0;v<4;++v)for(unsigned u=0;u<4;++u){
            const auto px=tx*4+u,py=ty*4+v,k=v*4+u;
            const auto point=projective_detail::project(h,{(px+.5)/32.,(py+.5)/32.});
            if(!point)continue;
            const auto q=sample(b,(*point)[0],(*point)[1]);if(!q)continue;
            const double p=a.luma[py*32+px];
            if(!std::isfinite(p)||p<0||p>1||!std::isfinite(*q)||*q<0||*q>1)throw std::invalid_argument("Invalid geometry sample");
            x[k]=p;y[k]=*q;mask[k]=true;++n;++overlap;
            sx+=p;sy+=*q;xx+=p*p;yy+=(*q)*(*q);xy+=p*(*q);
        }
        if(n<12)continue;
        xx-=sx*sx/n;yy-=sy*sy/n;xy-=sx*sy/n;
        if(xx<.0004*n)continue;
        ++valid;
        if(yy<.0004*n)continue;
        const auto corr=xy/std::sqrt(xx*yy),gain=xy/yy,bias=(sx-gain*sy)/n;
        if(corr<.94||gain<.5||gain>2||std::abs(bias)>.25)continue;
        double err{},ga{},gb{},gc{};
        for(unsigned v=0;v<4;++v)for(unsigned u=0;u<4;++u){
            const auto k=v*4+u;if(!mask[k])continue;
            const auto e=x[k]-gain*y[k]-bias;err+=e*e;
            const auto gradient=[&](unsigned l){
                if(!mask[l])return;
                const auto p=x[l]-x[k],q=y[l]-y[k];ga+=p*p;gb+=q*q;gc+=p*q;
            };
            if(u<3)gradient(k+1);
            if(v<3)gradient(k+4);
        }
        const auto gradient=ga>1e-6&&gb>1e-6?gc/std::sqrt(ga*gb):0.;
        if(std::sqrt(err/n)>.035||gradient<.90)continue;
        ++good;quadrants|=1u<<((ty/4)*2+tx/4);
        score+=std::clamp((corr+gradient)*.5,0.,1.);
    }
    result.overlap=static_cast<double>(overlap)/1024;
    result.support=valid?static_cast<double>(good)/static_cast<double>(valid):0.;
    result.score=good?score/static_cast<double>(good):0.;
    result.verified=result.overlap>=.25&&good>=8&&static_cast<double>(good)>=.35*static_cast<double>(overlap)/16&&std::popcount(quadrants)>=2&&result.support>=.70&&result.score>=.94;
    return result;
}
inline WarpEvidence verify_warp(const ImageDetail& a,const ImageDetail& b,const H& h){
    for(const auto* d:{&a,&b})for(float x:d->luma)if(!std::isfinite(x)||x<0||x>1)throw std::invalid_argument("Invalid warp detail");
    const auto inv=projective_detail::inverse(h);
    if(!inv||!projective_detail::safe_domain(h,*inv,1,1))return {};
    const auto f=one_way(a,b,h),r=one_way(b,a,*inv);
    return {std::min(f.score,r.score),std::min(f.overlap,r.overlap),std::min(f.support,r.support),f.verified&&r.verified};
}
inline LocalFeatures features(const ImageDetail& d,std::stop_token stop){
    // Existing worker protocol contains area thumbnails, not full-resolution
    // keypoints. This intentionally does not fabricate extra detail.
    std::array<std::byte,32*32*3> bytes{};
    for(std::size_t i=0;i<d.luma.size();++i){
        const auto x=d.luma[i];if(!std::isfinite(x)||x<0||x>1)throw std::invalid_argument("Invalid geometry detail");
        const auto value=static_cast<unsigned char>(std::lround(x*255));
        for(unsigned c=0;c<3;++c)bytes[i*3+c]=static_cast<std::byte>(value);
    }
    return describe_local({32,32,bytes},stop);
}
inline LocalFeatures features(const VideoSample& sample,std::stop_token stop){
    if(sample.geometry){local_detail::validate(*sample.geometry);return *sample.geometry;}
    return features(sample.detail,stop);
}
inline std::array<std::uint32_t,4> local_keys(const LocalPoint& p){
    std::array<std::uint32_t,4> keys{};
    for(unsigned k=0;k<4;++k){
        auto code=0x80000000u|(k<<16);
        for(unsigned i=0;i<16;++i)if(p.descriptor[k*16+i]>0)code|=1u<<i;
        keys[k]=code;
    }
    return keys;
}
inline std::optional<std::uint32_t> tile_key(const ImageDetail& d,unsigned tile){
    const auto x0=(tile%4)*8,y0=(tile/4)*8;
    double mean{},sq{};for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x){
        const double v=d.luma[(y0+y)*32+x0+x];mean+=v;sq+=v*v;
    }
    mean/=64;if(sq/64-mean*mean<.002)return {};
    std::uint32_t key=tile<<16,seed=39214717u;
    for(unsigned k=0;k<16;++k){
        seed=1664525u*seed+1013904223u;const auto a=(seed>>10)%64;
        seed=1664525u*seed+1013904223u;const auto b=(seed>>10)%64;
        if(d.luma[(y0+a/8)*32+x0+a%8]>d.luma[(y0+b/8)*32+x0+b%8])key|=1u<<k;
    }
    return key;
}
inline std::optional<H> crop_transform(const ImageRegistration& r){
    using P=projective_detail::Point;
    const std::array<P,4> x{{{0,0},{1,0},{0,1},{1,1}}};
    std::array<P,4> y{};
    for(std::size_t k=0;k<4;++k){
        const auto u=(x[k][0]*32-r.x)/r.width,v=(x[k][1]*32-r.y)/r.height;
        switch(r.turn){case 1:y[k]={v,1-u};break;case 2:y[k]={1-u,1-v};break;
            case 3:y[k]={1-v,u};break;default:y[k]={u,v};}
    }
    const auto h=projective_detail::fit(x,y);if(!h)return {};
    return r.left_is_container?h:projective_detail::inverse(*h);
}
struct Registration {unsigned mode{};double score{};H transform{};};
// Mode 7: off-center crop/photometric registration; 8: similarity;
// 9: affine; 10: projective; 11: distributed robust overlay.
inline std::optional<Registration> verify_pair(const VideoSample& a,const VideoSample& b,
    const LocalFeatures& fa,const LocalFeatures& fb,bool overlay,bool geometry,std::stop_token stop){
    if(overlay){
        const auto w=verify_warp(a.detail,b.detail,identity);
        if(w.verified)return Registration{11,w.score,identity};
    }
    if(!geometry)return {};
    const auto& x=a.frame.grid;const auto& y=b.frame.grid;
    const auto g=register_image(a.detail,b.detail,x.width,x.height,y.width,y.height,true,stop);
    if(g.verified){
        const auto h=crop_transform(g);
        if(h)return Registration{7,std::clamp((g.correlation+g.gradient_cosine)*.5,0.,1.),*h};
    }
    const auto l=verify_local(fa,fb,stop);
    if(l.verified){
        const auto& t=l.transform;const H h{t[0],t[1],t[2],t[3],t[4],t[5],0,0,1};
        const auto w=verify_warp(a.detail,b.detail,h);
        if(w.verified)return Registration{l.affine?9u:8u,w.score,h};
    }
    const auto p=verify_projective(fa,fb,stop);
    if(p.verified){
        const auto w=verify_warp(a.detail,b.detail,p.homography);
        if(w.verified)return Registration{10,w.score,p.homography};
    }
    return {};
}
struct GeoVote{std::uint64_t points{};std::uint32_t tiles{};};
struct GeoIndex {
    std::unordered_map<std::uint32_t,std::vector<std::size_t>> postings;
    std::vector<LocalFeatures> local;
    std::size_t posting_count{};
};
// Independent tile and local-descriptor candidate channels. Only a
// multi-tile or multi-keypoint vote may trigger expensive registration.
inline bool index_source(const VideoObservation& a,GeoIndex& index,std::size_t posting_limit,std::stop_token stop){
    index.local.resize(a.samples.size());
    for(std::size_t i=0;i<a.samples.size();++i){
        if(stop.stop_requested())throw Cancelled{};
        if(!a.samples[i].has_detail)continue;
        auto& f=index.local[i];f=features(a.samples[i],stop);
        std::vector<std::uint32_t> keys;
        for(const auto& point:f.points)for(auto key:local_keys(point))keys.push_back(key);
        for(unsigned t=0;t<16;++t)if(auto key=tile_key(a.samples[i].detail,t))keys.push_back(*key);
        std::sort(keys.begin(),keys.end());keys.erase(std::unique(keys.begin(),keys.end()),keys.end());
        if(keys.size()>posting_limit-index.posting_count)return false;
        for(auto key:keys)index.postings[key].push_back(i);
        index.posting_count+=keys.size();
    }
    return true;
}
}
}
