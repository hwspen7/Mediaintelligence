#pragma once
#include "image_processing/visual_features.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace media {
inline constexpr std::size_t local_limit=128;
struct LocalPoint {
    float x{},y{},scale{};
    std::array<std::int8_t,64> descriptor{};
};
struct LocalFeatures {
    unsigned width{},height{};
    std::vector<LocalPoint> points;
};
namespace local_detail {
struct Plane {
    unsigned w{},h{};
    std::vector<float> pixels;
    double at(unsigned x,unsigned y)const{return pixels[y*w+x];}
    double sample(double x,double y)const{
        x=std::clamp(x,0.,static_cast<double>(w-1));
        y=std::clamp(y,0.,static_cast<double>(h-1));
        const auto i=static_cast<unsigned>(x),j=static_cast<unsigned>(y);
        const auto k=std::min(i+1,w-1),l=std::min(j+1,h-1);
        const auto u=x-i,v=y-j;
        return (1-v)*((1-u)*at(i,j)+u*at(k,j))+v*((1-u)*at(i,l)+u*at(k,l));
    }
};
inline Plane plane(RgbView image,std::stop_token stop){
    if(!image.width||!image.height||image.width>8192||image.height>8192||
        static_cast<std::uint64_t>(image.width)*image.height*3!=image.pixels.size()||
        image.pixels.size()>bmp_ipc_limit)throw std::invalid_argument("Invalid local image extent");
    const auto longest=std::max(image.width,image.height);
    const auto divisor=std::max(192u,longest);
    Plane p{std::max(1u,image.width*192/divisor),std::max(1u,image.height*192/divisor),{}};
    p.pixels.resize(p.w*p.h);
    for(unsigned y=0;y<p.h;++y){
        if(stop.stop_requested())throw Cancelled{};
        for(unsigned x=0;x<p.w;++x){
            const auto x0=x*image.width/p.w,x1=(x+1)*image.width/p.w;
            const auto y0=y*image.height/p.h,y1=(y+1)*image.height/p.h;
            std::uint64_t sum{};
            for(unsigned yy=y0;yy<y1;++yy)for(unsigned xx=x0;xx<x1;++xx){
                const auto i=(static_cast<std::size_t>(yy)*image.width+xx)*3;
                sum+=77u*std::to_integer<unsigned>(image.pixels[i])+150u*std::to_integer<unsigned>(image.pixels[i+1])+
                    29u*std::to_integer<unsigned>(image.pixels[i+2]);
            }
            p.pixels[y*p.w+x]=static_cast<float>(static_cast<double>(sum)/(256.*255*(x1-x0)*(y1-y0)));
        }
    }
    return p;
}
struct Corner {unsigned x{},y{},step{};double score{};};
inline double corner(const Plane& p,unsigned x,unsigned y,unsigned step){
    double xx{},xy{},yy{};
    for(int j=-2;j<=2;++j)for(int i=-2;i<=2;++i){
        const auto u=static_cast<unsigned>(static_cast<int>(x)+i*static_cast<int>(step));
        const auto v=static_cast<unsigned>(static_cast<int>(y)+j*static_cast<int>(step));
        const auto dx=p.at(u+step,v)-p.at(u-step,v),dy=p.at(u,v+step)-p.at(u,v-step);
        xx+=dx*dx;xy+=dx*dy;yy+=dy*dy;
    }
    return (xx+yy-std::sqrt((xx-yy)*(xx-yy)+4*xy*xy))/50;
}
inline bool descriptor(const Plane& p,const Corner& c,LocalPoint& out){
    // Intensity-centroid orientation, then a normalized 8x8 patch.
    // This is a custom descriptor, not an implementation of SIFT or ORB.
    double mx{},my{};
    const auto center=p.at(c.x,c.y);
    for(int y=-5;y<=5;++y)for(int x=-5;x<=5;++x){
        if(x*x+y*y>25)continue;
        const auto v=p.sample(c.x+x*static_cast<double>(c.step),c.y+y*static_cast<double>(c.step))-center;
        mx+=x*v;my+=y*v;
    }
    const auto norm=std::hypot(mx,my);
    if(norm<.10)return false;
    const auto cs=mx/norm,sn=my/norm;
    std::array<double,64> patch{};
    double mean{},energy{};
    for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x){
        const auto u=(static_cast<double>(x)-3.5)*c.step,v=(static_cast<double>(y)-3.5)*c.step;
        auto& value=patch[y*8+x];
        value=p.sample(c.x+cs*u-sn*v,c.y+sn*u+cs*v);mean+=value;
    }
    mean/=64;
    for(auto v:patch)energy+=(v-mean)*(v-mean);
    if(energy<.04)return false;
    const auto scale=96/std::sqrt(energy);
    const auto longest=static_cast<double>(std::max(p.w,p.h));
    out.x=static_cast<float>((c.x+.5)/longest);
    out.y=static_cast<float>((c.y+.5)/longest);
    out.scale=static_cast<float>(c.step/longest);
    for(unsigned i=0;i<64;++i)out.descriptor[i]=static_cast<std::int8_t>(std::clamp(std::lround((patch[i]-mean)*scale),-127l,127l));
    return true;
}
inline unsigned distance(const LocalPoint& a,const LocalPoint& b){
    unsigned sum{};
    for(unsigned i=0;i<64;++i){
        const auto d=static_cast<int>(a.descriptor[i])-static_cast<int>(b.descriptor[i]);
        sum+=static_cast<unsigned>(d*d);
    }
    return sum;
}
inline void validate(const LocalFeatures& f){
    if(!f.width||!f.height||f.width>8192||f.height>8192||f.points.size()>local_limit)
        throw std::invalid_argument("Invalid local feature extent");
    for(const auto& p:f.points)
        if(!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.scale)||
           p.x<0||p.x>1||p.y<0||p.y>1||p.scale<=0||p.scale>1)
            throw std::invalid_argument("Invalid local point");
}
}
inline LocalFeatures describe_local(RgbView image,std::stop_token stop={}){
    using namespace local_detail;
    const auto p=plane(image,stop);
    LocalFeatures result{image.width,image.height,{}};
    // Independently reserve capacity for each scale; no single dense texture
    // can consume the entire multi-scale feature set.
    for(unsigned step:{1u,2u,3u}){
        const auto margin=6*step+1;
        if(p.w<=2*margin||p.h<=2*margin)continue;
        std::vector<Corner> candidates;
        for(unsigned y=margin;y<p.h-margin;++y){
            if(stop.stop_requested())throw Cancelled{};
            for(unsigned x=margin;x<p.w-margin;++x){
                const auto score=corner(p,x,y,step);
                if(score>.0006)candidates.push_back({x,y,step,score});
            }
        }
        std::sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){
            if(a.score!=b.score)return a.score>b.score;
            if(a.y!=b.y)return a.y<b.y;
            return a.x<b.x;
        });
        std::vector<Corner> chosen;
        std::array<unsigned,16> tiles{};
        for(const auto& c:candidates){
            if(chosen.size()>=42)break;
            const auto tile=(c.y*4/p.h)*4+c.x*4/p.w;
            if(tiles[tile]>=5)continue;
            if(std::ranges::any_of(chosen,[&](const auto& q){
                return std::hypot(static_cast<double>(c.x)-q.x,static_cast<double>(c.y)-q.y)<5*step;
            }))continue;
            LocalPoint point;
            if(!descriptor(p,c,point))continue;
            chosen.push_back(c);++tiles[tile];result.points.push_back(point);
        }
    }
    return result;
}
struct LocalGeometry {
    std::size_t matches{},inliers{};
    double inlier_ratio{},scale{},rotation_degrees{},rms{},left_extent{},right_extent{};
    bool verified{},affine{};
    std::array<double,6> transform{};
};
// Mutual ratio-filtered matches, followed by exhaustive deterministic
// two-point similarity consensus (bounded by 128 correspondences).
// A bounded affine fallback uses three noncollinear matches when the
// similarity model fails. No projective or reflection claim.
inline LocalGeometry verify_local(const LocalFeatures& a,const LocalFeatures& b,std::stop_token stop={}){
    using namespace local_detail;
    validate(a);validate(b);
    struct Neighbor {std::size_t index{};unsigned first=std::numeric_limits<unsigned>::max(),second=first;};
    std::vector<Neighbor> ab(a.points.size()),ba(b.points.size());
    const auto update=[](Neighbor& n,unsigned d,std::size_t i){
        if(d<n.first){n.second=n.first;n.first=d;n.index=i;}
        else if(d<n.second)n.second=d;
    };
    for(std::size_t i=0;i<a.points.size();++i){
        if(stop.stop_requested())throw Cancelled{};
        for(std::size_t j=0;j<b.points.size();++j){
            const auto d=distance(a.points[i],b.points[j]);
            update(ab[i],d,j);update(ba[j],d,i);
        }
    }
    const auto unique=[](const Neighbor& n){
        return n.first<=1800&&n.second!=std::numeric_limits<unsigned>::max()&&
            static_cast<double>(n.first)<.72*static_cast<double>(n.second);
    };
    std::vector<std::pair<std::size_t,std::size_t>> pairs;
    for(std::size_t i=0;i<ab.size();++i)if(unique(ab[i])){
        const auto j=ab[i].index;
        if(unique(ba[j])&&ba[j].index==i)pairs.emplace_back(i,j);
    }
    LocalGeometry best;best.matches=pairs.size();
    if(pairs.size()<8)return best;
    const auto point_a=[&](std::size_t i)->const LocalPoint&{return a.points[pairs[i].first];};
    const auto point_b=[&](std::size_t i)->const LocalPoint&{return b.points[pairs[i].second];};
    for(std::size_t i=0;i<pairs.size();++i){
        if(stop.stop_requested())throw Cancelled{};
        for(std::size_t j=i+1;j<pairs.size();++j){
            const auto& p=point_a(i);const auto& q=point_a(j);
            const auto& r=point_b(i);const auto& s=point_b(j);
            const double dx=q.x-p.x,dy=q.y-p.y,ux=s.x-r.x,uy=s.y-r.y;
            const auto denom=dx*dx+dy*dy;
            if(denom<.0025||ux*ux+uy*uy<.0025)continue;
            const auto c=(dx*ux+dy*uy)/denom,t=(dx*uy-dy*ux)/denom,scale=std::hypot(c,t);
            if(scale<.25||scale>4)continue;
            const auto tx=r.x-c*p.x+t*p.y,ty=r.y-t*p.x-c*p.y;
            std::size_t count{};
            double error{},ax0=1,ay0=1,bx0=1,by0=1,ax1=0,ay1=0,bx1=0,by1=0;
            for(std::size_t k=0;k<pairs.size();++k){
                const auto& l=point_a(k);const auto& v=point_b(k);
                const auto ex=c*l.x-t*l.y+tx-v.x,ey=t*l.x+c*l.y+ty-v.y;
                const auto e=ex*ex+ey*ey;
                if(e>.000225)continue;
                ++count;error+=e;
                ax0=std::min(ax0,static_cast<double>(l.x));ax1=std::max(ax1,static_cast<double>(l.x));
                ay0=std::min(ay0,static_cast<double>(l.y));ay1=std::max(ay1,static_cast<double>(l.y));
                bx0=std::min(bx0,static_cast<double>(v.x));bx1=std::max(bx1,static_cast<double>(v.x));
                by0=std::min(by0,static_cast<double>(v.y));by1=std::max(by1,static_cast<double>(v.y));
            }
            if(count<8)continue;
            const auto rms=std::sqrt(error/static_cast<double>(count));
            const auto ea=(ax1-ax0)*(ay1-ay0),eb=(bx1-bx0)*(by1-by0);
            const auto ratio=static_cast<double>(count)/static_cast<double>(pairs.size());
            const bool verified=ratio>=.65&&ea>=.025&&eb>=.025&&rms<=.012;
            if((verified&&!best.verified)||(verified==best.verified&&(count>best.inliers||
               (count==best.inliers&&rms<best.rms))))
                best={pairs.size(),count,ratio,scale,std::atan2(t,c)*57.29577951308232,rms,ea,eb,verified,false,{c,-t,tx,t,c,ty}};
        }
    }
    if(best.verified)return best;
    // Uniform deterministic subset of correspondences, at most C(24,3)
    // hypotheses; reject degenerate, mirrored and highly ill-conditioned maps.
    const auto sample_count=std::min<std::size_t>(24,pairs.size());
    for(std::size_t i=0;i<sample_count;++i){
        if(stop.stop_requested())throw Cancelled{};
        for(std::size_t j=i+1;j<sample_count;++j)for(std::size_t k=j+1;k<sample_count;++k){
            const auto pi=i*pairs.size()/sample_count,pj=j*pairs.size()/sample_count,pk=k*pairs.size()/sample_count;
            const auto& p=point_a(pi);const auto& q=point_a(pj);const auto& r=point_a(pk);
            const auto& u=point_b(pi);const auto& v=point_b(pj);const auto& w=point_b(pk);
            const double x=q.x-p.x,y=q.y-p.y,z=r.x-p.x,t=r.y-p.y;
            const double det=x*t-y*z;
            if(std::abs(det)<.005)continue;
            const double bx=v.x-u.x,by=v.y-u.y,cx=w.x-u.x,cy=w.y-u.y;
            const double a00=(bx*t-cx*y)/det,a01=(cx*x-bx*z)/det;
            const double a10=(by*t-cy*y)/det,a11=(cy*x-by*z)/det;
            const auto determinant=a00*a11-a01*a10;
            if(determinant<.0625||determinant>16)continue;
            const auto norm=a00*a00+a01*a01+a10*a10+a11*a11;
            const auto max_sv=std::sqrt((norm+std::sqrt(std::max(0.,norm*norm-4*determinant*determinant)))/2);
            const auto min_sv=determinant/max_sv;
            if(min_sv<.25||max_sv>4||max_sv/min_sv>2.5)continue;
            const auto tx=u.x-a00*p.x-a01*p.y,ty=u.y-a10*p.x-a11*p.y;
            std::size_t count{};
            double error{},ax0=1,ay0=1,bx0=1,by0=1,ax1=0,ay1=0,bx1=0,by1=0;
            for(std::size_t l=0;l<pairs.size();++l){
                const auto& ap=point_a(l);const auto& bp=point_b(l);
                const auto ex=a00*ap.x+a01*ap.y+tx-bp.x,ey=a10*ap.x+a11*ap.y+ty-bp.y;
                const auto e=ex*ex+ey*ey;
                if(e>.000225)continue;
                ++count;error+=e;
                ax0=std::min(ax0,static_cast<double>(ap.x));ax1=std::max(ax1,static_cast<double>(ap.x));
                ay0=std::min(ay0,static_cast<double>(ap.y));ay1=std::max(ay1,static_cast<double>(ap.y));
                bx0=std::min(bx0,static_cast<double>(bp.x));bx1=std::max(bx1,static_cast<double>(bp.x));
                by0=std::min(by0,static_cast<double>(bp.y));by1=std::max(by1,static_cast<double>(bp.y));
            }
            if(count<10)continue;
            const auto rms=std::sqrt(error/static_cast<double>(count));
            const auto ea=(ax1-ax0)*(ay1-ay0),eb=(bx1-bx0)*(by1-by0);
            const auto ratio=static_cast<double>(count)/static_cast<double>(pairs.size());
            if(ratio<.75||ea<.04||eb<.04||rms>.010)continue;
            if(!best.verified||count>best.inliers||(count==best.inliers&&rms<best.rms))
                best={pairs.size(),count,ratio,std::sqrt(determinant),
                    std::atan2(a10-a01,a00+a11)*57.29577951308232,rms,ea,eb,true,true,{a00,a01,tx,a10,a11,ty}};
        }
    }
    return best;
}
}
