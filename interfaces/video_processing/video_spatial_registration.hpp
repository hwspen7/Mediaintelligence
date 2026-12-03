#pragma once
#include "image_processing/image_registration.hpp"
#include "image_processing/projective_geometry.hpp"
#include "video_processing/video_intelligence.hpp"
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
inline WarpEvidence one_way(const ImageDetail& a,const ImageDetail& b,const H& h,bool common_scale=false){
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
            double p{},qsum{};
            if(common_scale){
                // Integrate the same physical footprint in both domains.
                // An invalid subpoint invalidates the whole footprint.
                bool inside=true;
                for(double dy:{-.85,0.,.85})for(double dx:{-.85,0.,.85}){
                    const auto sample_x=(px+.5+dx)/32.,sample_y=(py+.5+dy)/32.;
                    const auto av=sample(a,sample_x,sample_y);
                    const auto pt=projective_detail::project(h,{sample_x,sample_y});
                    const auto bv=pt?sample(b,(*pt)[0],(*pt)[1]):std::nullopt;
                    if(!av||!bv){inside=false;continue;}
                    p+=*av/9;qsum+=*bv/9;
                }
                if(!inside)continue;
            }else{
                const auto pt=projective_detail::project(h,{(px+.5)/32.,(py+.5)/32.});
                if(!pt)continue;
                const auto bv=sample(b,(*pt)[0],(*pt)[1]);if(!bv)continue;
                p=a.luma[py*32+px];qsum=*bv;
            }
            const auto q=std::optional<double>{qsum};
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
inline WarpEvidence verify_warp(const ImageDetail& a,const ImageDetail& b,const H& h,bool common_scale=false){
    for(const auto* d:{&a,&b})for(float x:d->luma)if(!std::isfinite(x)||x<0||x>1)throw std::invalid_argument("Invalid warp detail");
    const auto inv=projective_detail::inverse(h);
    if(!inv||!projective_detail::safe_domain(h,*inv,1,1))return {};
    const auto f=one_way(a,b,h,common_scale),r=one_way(b,a,*inv,common_scale);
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
// Direct registration for sparse or low-texture keypoint cases. Fit on a
// subsampled lattice, validate with distributed photometric/gradient tiles.
using DirectParameters=std::array<double,8>;
inline H direct_matrix(const DirectParameters& p){
    const auto z=1.-.5*(p[6]+p[7]);
    return {(p[0]+.5*p[6])/z,(p[1]+.5*p[7])/z,(p[2]-.5*(p[0]+p[1])+.5*z)/z,
            (p[3]+.5*p[6])/z,(p[4]+.5*p[7])/z,(p[5]-.5*(p[3]+p[4])+.5*z)/z,p[6]/z,p[7]/z,1.};
}
struct DirectFit{DirectParameters p{};double loss=10.;};
inline double direct_loss(const ImageDetail& source,const ImageDetail& target,const DirectParameters& p,unsigned side){
    const auto determinant=p[0]*p[4]-p[1]*p[3];
    if(determinant<.16||determinant>6||std::abs(p[2])>.65||std::abs(p[5])>.65||
       std::abs(p[6])+std::abs(p[7])>.8)return 10.;
    double sx{},sy{},xx{},yy{},xy{};unsigned count{};
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
        const auto u=(x+.5)/side-.5,v=(y+.5)/side-.5;
        const auto z=1+p[6]*u+p[7]*v;
        const auto a=sample(source,.5+(p[0]*u+p[1]*v+p[2])/z,.5+(p[3]*u+p[4]*v+p[5])/z);
        const auto b=sample(target,u+.5,v+.5);
        if(!a||!b)continue;
        sx+=*a;sy+=*b;xx+=(*a)*(*a);yy+=(*b)*(*b);xy+=(*a)*(*b);++count;
    }
    if(count<side*side/2)return 10.;
    const auto n=static_cast<double>(count);
    const auto vx=xx-sx*sx/n,vy=yy-sy*sy/n,cov=xy-sx*sy/n;
    if(vx<.0004*n||vy<.0004*n||cov<=0)return 10.;
    const auto corr=std::clamp(cov/std::sqrt(vx*vy),0.,1.);
    const auto raw=std::max(0.,(xx+yy-2*xy)/n);
    return 1-corr+raw+.004*(1-n/(side*side));
}
inline DirectFit direct_refine(const ImageDetail& a,const ImageDetail& b,DirectFit fit,unsigned dimensions,unsigned side,
    double initial,std::stop_token stop){
    fit.loss=direct_loss(a,b,fit.p,side);
    const std::array<unsigned,8> order{2,5,0,1,3,4,6,7};
    for(double step=initial;step>=.0015;step*=.5){
        for(unsigned pass=0;pass<12;++pass){
            if(stop.stop_requested())throw Cancelled{};
            bool changed=false;
            for(unsigned k=0;k<dimensions;++k){
                const auto index=order[k];
                auto best=fit;
                for(double sign:{-1.,1.}){
                    auto p=fit.p;p[index]+=sign*step;
                    if(dimensions==4){if(index==0)p[4]=p[0];if(index==1)p[3]=-p[1];}
                    const auto loss=direct_loss(a,b,p,side);
                    if(loss<best.loss-1e-9)best={p,loss};
                }
                if(best.loss<fit.loss){fit=best;changed=true;}
            }
            if(!changed)break;
        }
    }
    return fit;
}
inline std::vector<DirectFit> direct_seeds(const ImageDetail& a,const ImageDetail& b,std::stop_token stop){
    std::vector<DirectFit> top;
    const auto add=[&](DirectParameters p){
        const auto cost=direct_loss(a,b,p,8);
        if(cost>.40)return;
        auto it=std::lower_bound(top.begin(),top.end(),cost,[](const auto& x,double y){return x.loss<y;});
        top.insert(it,{p,cost});if(top.size()>5)top.pop_back();
    };
    for(unsigned turn=0;turn<12;++turn){
        if(stop.stop_requested())throw Cancelled{};
        const auto theta=static_cast<double>(turn)*.523598775598298873;
        for(double scale:{.50,.68,.84,1.,1.22,1.48,1.8})for(double dx:{-.24,-.12,0.,.12,.24})for(double dy:{-.24,-.12,0.,.12,.24}){
            const auto c=scale*std::cos(theta),sn=scale*std::sin(theta);
            add({c,-sn,dx,sn,c,dy,0,0});
        }
    }
    return top;
}
inline std::optional<Registration> direct_register(const ImageDetail& a,const ImageDetail& b,const std::vector<DirectFit>& top,std::stop_token stop){
    // Fit target -> source, report source -> target.
    DirectFit sim,aff,pro;
    for(auto seed:top){
        seed=direct_refine(a,b,seed,4,16,.06,stop);
        if(seed.loss<sim.loss)sim=seed;
    }
    if(sim.loss>.40)return {};
    sim=direct_refine(a,b,sim,4,32,.025,stop);
    aff=direct_refine(a,b,sim,6,32,.035,stop);
    pro=direct_refine(a,b,aff,8,32,.06,stop);
    for(double g:{-.24,0.,.24})for(double h:{-.24,0.,.24}){
        if(g==0&&h==0)continue;
        DirectFit seed{{1,0,0,0,1,0,g,h},0};
        seed=direct_refine(a,b,seed,8,16,.05,stop);
        if(seed.loss<.10){
            seed=direct_refine(a,b,seed,8,32,.025,stop);
            if(seed.loss<pro.loss)pro=seed;
        }
    }
    const auto verify=[&](const DirectFit& fit,unsigned mode)->std::optional<Registration>{
        auto h=projective_detail::inverse(direct_matrix(fit.p));if(!h||std::abs((*h)[8])<.1)return {};
        const auto z=(*h)[8];for(auto& v:*h)v/=z;
        const auto w=verify_warp(a,b,*h,true);
        if(!w.verified)return {};
        return Registration{mode,w.score,*h};
    };
    // Prefer a more expressive model only for a material fit improvement.
    // All models pass the same distributed verification thresholds.
    const bool perspective=std::hypot(pro.p[6],pro.p[7])>.07&&pro.loss+.0005<aff.loss*.82;
    const bool affine=aff.loss+.0005<sim.loss*.82&&
        (std::abs(aff.p[0]-aff.p[4])+std::abs(aff.p[1]+aff.p[3])>.035);
    const auto crop=std::abs(sim.p[1])<.035&&std::abs(sim.p[3])<.035&&sim.p[0]>.35&&
        (std::abs(sim.p[0]-1)>.08||std::hypot(sim.p[2],sim.p[5])>.05);
    if(perspective)if(auto result=verify(pro,10))return result;
    if(affine)if(auto result=verify(aff,9))return result;
    if(auto result=verify(sim,crop?7u:8u))return result;
    if(auto result=verify(aff,9))return result;
    return verify(pro,10);
}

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
        if(h){const auto w=verify_warp(a.detail,b.detail,*h,true);if(w.verified)return Registration{7,w.score,*h};}
    }
    const auto l=verify_local(fa,fb,stop);
    if(l.verified){
        const auto& t=l.transform;const H h{t[0],t[1],t[2],t[3],t[4],t[5],0,0,1};
        const auto w=verify_warp(a.detail,b.detail,h,true);
        if(w.verified)return Registration{l.affine?9u:8u,w.score,h};
    }
    const auto p=verify_projective(fa,fb,stop);
    if(p.verified){
        const auto w=verify_warp(a.detail,b.detail,p.homography,true);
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
