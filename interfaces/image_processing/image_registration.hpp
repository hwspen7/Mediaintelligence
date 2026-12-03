#pragma once
#include "image_processing/perceptual_image.hpp"
namespace media {
struct ImageRegistration {
    double correlation{},gradient_cosine{},residual{},tile_coverage{},area{};
    unsigned x{},y{},width{},height{},turn{};
    bool left_is_container{},verified{};
};
namespace registration_detail {
struct Rect {unsigned x{},y{},w{},h{};};
inline double sample(const ImageDetail& d,Rect r,unsigned x,unsigned y,unsigned turn,unsigned side){
    // Bilinear sampling at cell centers. All rectangles and turns are
    // internally generated and remain inside the normalized image domain.
    const auto u=std::clamp(r.x+(static_cast<double>(x)+.5)*r.w/side-.5,0.,31.);
    const auto v=std::clamp(r.y+(static_cast<double>(y)+.5)*r.h/side-.5,0.,31.);
    const auto ix=static_cast<unsigned>(u),iy=static_cast<unsigned>(v);
    const auto nx=std::min(ix+1,31u),ny=std::min(iy+1,31u);
    const auto dx=u-ix,dy=v-iy;
    const auto p=[&](unsigned a,unsigned b){return perceptual_detail::pixel(d,a,b,turn);};
    return (1-dy)*((1-dx)*p(ix,iy)+dx*p(nx,iy))+dy*((1-dx)*p(ix,ny)+dx*p(nx,ny));
}
template<unsigned side>struct Patch {
    std::array<double,side*side> v{};
    double mean{},energy{};
};
template<unsigned side>inline Patch<side> patch(const ImageDetail& d,Rect r,unsigned turn){
    Patch<side> p;
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
        const auto value=sample(d,r,x,y,turn,side);
        p.v[y*side+x]=value;p.mean+=value;
    }
    p.mean/=side*side;
    for(auto v:p.v)p.energy+=(v-p.mean)*(v-p.mean);
    return p;
}
template<unsigned side>inline double correlation(const Patch<side>& a,const Patch<side>& b){
    if(a.energy<.0004*side*side||b.energy<.0004*side*side)return -1;
    double cross{};
    for(unsigned i=0;i<side*side;++i)cross+=(a.v[i]-a.mean)*(b.v[i]-b.mean);
    return std::clamp(cross/std::sqrt(a.energy*b.energy),-1.,1.);
}
inline ImageRegistration verify(const ImageDetail& container,const ImageDetail& other,Rect r,unsigned turn,bool left){
    const auto a=patch<16>(container,r,0),b=patch<16>(other,{0,0,32,32},turn);
    ImageRegistration out;
    out.correlation=correlation(a,b);out.area=static_cast<double>(r.w*r.h)/1024;
    out.x=r.x;out.y=r.y;out.width=r.w;out.height=r.h;out.turn=turn;out.left_is_container=left;
    if(out.correlation<.94)return out;
    // Fit positive global affine photometry; test independent signed spatial
    // gradients and require distributed residual support, not one good patch.
    const auto gain=out.correlation*std::sqrt(a.energy/b.energy);
    const auto bias=a.mean-gain*b.mean;
    if(gain<.5||gain>2||std::abs(bias)>.30)return out;
    double aa{},bb{},ab{},err{};
    std::array<double,16> tiles{};
    for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x){
        const auto i=y*16+x;
        const auto delta=a.v[i]-gain*b.v[i]-bias;
        err+=delta*delta;tiles[(y/4)*4+x/4]+=delta*delta;
        const auto grad=[&](unsigned j){
            const auto da=a.v[j]-a.v[i],db=b.v[j]-b.v[i];
            aa+=da*da;bb+=db*db;ab+=da*db;
        };
        if(x<15)grad(i+1);
        if(y<15)grad(i+16);
    }
    out.residual=std::sqrt(err/256);
    out.gradient_cosine=aa>.04&&bb>.04?std::clamp(ab/std::sqrt(aa*bb),-1.,1.):0;
    for(const auto error:tiles)if(std::sqrt(error/16)<=.045)out.tile_coverage+=1./16;
    out.verified=out.correlation>=.97&&out.gradient_cosine>=.94&&out.residual<=.035&&out.tile_coverage>=.875;
    return out;
}
}
// Bounded normalized-grid registration: quarter turns, axis-aligned crops,
// two-cell position and four-cell size steps. Not SIFT/ORB/homography.
inline ImageRegistration register_image(const ImageDetail& a,const ImageDetail& b,
    unsigned aw,unsigned ah,unsigned bw,unsigned bh,bool crops=true,std::stop_token stop={}){
    using namespace registration_detail;
    perceptual_detail::validate(a);perceptual_detail::validate(b);
    if(!valid_analysis_geometry(aw,ah)||!valid_analysis_geometry(bw,bh))
        throw std::invalid_argument("Invalid registration geometry");
    ImageRegistration best;
    const auto consider=[&](const ImageRegistration& e){
        if(e.verified&&(!best.verified||e.area>best.area||
            (e.area==best.area&&e.gradient_cosine>best.gradient_cosine)))best=e;
    };
    for(unsigned direction=0;direction<(crops?2u:1u);++direction){
        const auto& large=direction?b:a;const auto& small=direction?a:b;
        const auto lw=direction?bw:aw,lh=direction?bh:ah,sw=direction?aw:bw,sh=direction?ah:bh;
        for(unsigned turn=0;turn<4;++turn){
            if(stop.stop_requested())throw Cancelled{};
            const auto aspect=turn%2?static_cast<double>(sh)/sw:static_cast<double>(sw)/sh;
            const auto ratio=static_cast<double>(lw)/lh/aspect;
            if(ratio>=.9&&ratio<=1.1)consider(verify(large,small,{0,0,32,32},turn,direction==0));
            if(best.verified&&best.area==1)return best;
            if(!crops)continue;
            const auto reference=patch<8>(small,{0,0,32,32},turn);
            if(reference.energy<.0004*64)continue;
            struct Hypothesis{Rect r;double score;};
            std::vector<Hypothesis> top;
            for(unsigned w=16;w<=32;w+=4)for(unsigned h=16;h<=32;h+=4){
                if(stop.stop_requested())throw Cancelled{};
                if(w==32&&h==32)continue;
                const auto geometry=ratio*w/h;
                if(geometry<.9||geometry>1.1)continue;
                for(unsigned y=0;y+h<=32;y+=2)for(unsigned x=0;x+w<=32;x+=2){
                    const Rect r{x,y,w,h};
                    const auto score=correlation(patch<8>(large,r,0),reference);
                    if(score<.93)continue;
                    top.push_back({r,score});
                    std::sort(top.begin(),top.end(),[](const auto& l,const auto& q){return l.score>q.score;});
                    if(top.size()>6)top.pop_back();
                }
            }
            for(const auto& h:top)consider(verify(large,small,h.r,turn,direction==0));
        }
    }
    return best;
}
}
