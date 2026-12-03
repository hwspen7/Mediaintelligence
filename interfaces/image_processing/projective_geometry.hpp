#pragma once
#include "image_processing/local_geometry.hpp"
#include <optional>
namespace media {
struct ProjectiveEvidence {
    std::size_t matches{},inliers{};
    double ratio{},rms{},left_extent{},right_extent{};
    std::array<double,9> homography{};
    bool verified{};
};
namespace projective_detail {
using Point=std::array<double,2>;
using H=std::array<double,9>;
inline std::optional<Point> project(const H& h,Point p){
    const auto z=h[6]*p[0]+h[7]*p[1]+h[8];
    if(!std::isfinite(z)||std::abs(z)<.1)return {};
    const Point q{(h[0]*p[0]+h[1]*p[1]+h[2])/z,(h[3]*p[0]+h[4]*p[1]+h[5])/z};
    if(!std::isfinite(q[0])||!std::isfinite(q[1]))return {};
    return q;
}
inline std::optional<H> inverse(const H& h){
    H r{h[4]*h[8]-h[5]*h[7],h[2]*h[7]-h[1]*h[8],h[1]*h[5]-h[2]*h[4],
        h[5]*h[6]-h[3]*h[8],h[0]*h[8]-h[2]*h[6],h[2]*h[3]-h[0]*h[5],
        h[3]*h[7]-h[4]*h[6],h[1]*h[6]-h[0]*h[7],h[0]*h[4]-h[1]*h[3]};
    const double det=h[0]*r[0]+h[1]*r[3]+h[2]*r[6];
    if(!std::isfinite(det)||det<.01||det>32)return {};
    for(auto& v:r)v/=det;
    return r;
}
inline std::optional<H> fit(const std::array<Point,4>& a,const std::array<Point,4>& b){
    std::array<std::array<double,9>,8> m{};
    for(std::size_t i=0;i<4;++i){
        const auto x=a[i][0],y=a[i][1],u=b[i][0],v=b[i][1];
        m[2*i]={x,y,1,0,0,0,-u*x,-u*y,u};
        m[2*i+1]={0,0,0,x,y,1,-v*x,-v*y,v};
    }
    for(std::size_t j=0;j<8;++j){
        std::size_t pivot=j;
        for(std::size_t i=j+1;i<8;++i)if(std::abs(m[i][j])>std::abs(m[pivot][j]))pivot=i;
        if(std::abs(m[pivot][j])<1e-6)return {};
        std::swap(m[j],m[pivot]);
        const auto d=m[j][j];for(std::size_t k=j;k<9;++k)m[j][k]/=d;
        for(std::size_t i=0;i<8;++i)if(i!=j){
            const auto factor=m[i][j];for(std::size_t k=j;k<9;++k)m[i][k]-=factor*m[j][k];
        }
    }
    H h{};for(std::size_t i=0;i<8;++i)h[i]=m[i][8];h[8]=1;
    for(auto v:h)if(!std::isfinite(v)||std::abs(v)>8)return {};
    return h;
}
inline bool safe_domain(const H& h,const H& inv,double w,double ht){
    // Reject horizons, mirrors and extreme magnification over the complete
    // observed source rectangle, not just the sampled inlier positions.
    for(double y:{0.,ht/2,ht})for(double x:{0.,w/2,w}){
        const auto z=h[6]*x+h[7]*y+1;
        if(z<.35||z>3)return false;
        const auto p=project(h,{x,y});if(!p)return false;
        const auto q=project(inv,*p);if(!q||std::hypot((*q)[0]-x,(*q)[1]-y)>1e-6)return false;
        const auto dx=project(h,{x+.001,y}),dy=project(h,{x,y+.001});
        if(!dx||!dy)return false;
        const auto ux=((*dx)[0]-(*p)[0])*1000,uy=((*dx)[1]-(*p)[1])*1000;
        const auto vx=((*dy)[0]-(*p)[0])*1000,vy=((*dy)[1]-(*p)[1])*1000;
        const auto det=ux*vy-uy*vx;
        if(det<.04||det>25||std::hypot(ux,uy)>5||std::hypot(vx,vy)>5)return false;
    }
    return true;
}
}
// Custom bounded four-point projective consensus, with symmetric transfer
// error and independent spatial support. Never a full-duplicate verdict.
inline ProjectiveEvidence verify_projective(const LocalFeatures& a,const LocalFeatures& b,std::stop_token stop={}){
    using namespace projective_detail;
    local_detail::validate(a);local_detail::validate(b);
    struct Near{std::size_t index{};unsigned first=std::numeric_limits<unsigned>::max(),second=first;};
    std::vector<Near> ab(a.points.size()),ba(b.points.size());
    const auto update=[](Near& n,unsigned d,std::size_t k){
        if(d<n.first){n.second=n.first;n.first=d;n.index=k;}else if(d<n.second)n.second=d;
    };
    for(std::size_t i=0;i<a.points.size();++i){
        if(stop.stop_requested())throw Cancelled{};
        for(std::size_t j=0;j<b.points.size();++j){
            const auto d=local_detail::distance(a.points[i],b.points[j]);update(ab[i],d,j);update(ba[j],d,i);
        }
    }
    const auto unique=[](const Near& n){return n.first<=1800&&n.second!=std::numeric_limits<unsigned>::max()&&
        static_cast<double>(n.first)<.72*static_cast<double>(n.second);};
    std::vector<Point> left,right;
    for(std::size_t i=0;i<ab.size();++i)if(unique(ab[i])){
        const auto j=ab[i].index;
        if(unique(ba[j])&&ba[j].index==i){
            left.push_back({a.points[i].x,a.points[i].y});right.push_back({b.points[j].x,b.points[j].y});
        }
    }
    ProjectiveEvidence best;best.matches=left.size();
    if(left.size()<12)return best;
    const auto n=std::min<std::size_t>(20,left.size());
    const auto longest=static_cast<double>(std::max(a.width,a.height));
    for(std::size_t i=0;i<n;++i){
        if(stop.stop_requested())throw Cancelled{};
        for(std::size_t j=i+1;j<n;++j)for(std::size_t k=j+1;k<n;++k)for(std::size_t l=k+1;l<n;++l){
            const std::array ids{i*left.size()/n,j*left.size()/n,k*left.size()/n,l*left.size()/n};
            std::array<Point,4> p{},q{};
            for(std::size_t t=0;t<4;++t){p[t]=left[ids[t]];q[t]=right[ids[t]];}
            const auto h=fit(p,q);if(!h)continue;
            const auto inv=inverse(*h);if(!inv||!safe_domain(*h,*inv,a.width/longest,a.height/longest))continue;
            std::size_t count{};double error{},ax0=1,ay0=1,bx0=1,by0=1,ax1=0,ay1=0,bx1=0,by1=0;
            for(std::size_t t=0;t<left.size();++t){
                const auto f=project(*h,left[t]),r=project(*inv,right[t]);if(!f||!r)continue;
                const auto e=std::pow((*f)[0]-right[t][0],2)+std::pow((*f)[1]-right[t][1],2)+
                    std::pow((*r)[0]-left[t][0],2)+std::pow((*r)[1]-left[t][1],2);
                if(e>.00045)continue;
                ++count;error+=e;
                ax0=std::min(ax0,left[t][0]);ay0=std::min(ay0,left[t][1]);ax1=std::max(ax1,left[t][0]);ay1=std::max(ay1,left[t][1]);
                bx0=std::min(bx0,right[t][0]);by0=std::min(by0,right[t][1]);bx1=std::max(bx1,right[t][0]);by1=std::max(by1,right[t][1]);
            }
            if(count<12)continue;
            const auto ratio=static_cast<double>(count)/static_cast<double>(left.size());
            const auto rms=std::sqrt(error/(2*static_cast<double>(count)));
            const auto ea=(ax1-ax0)*(ay1-ay0),eb=(bx1-bx0)*(by1-by0);
            if(ratio<.8||rms>.01||ea<.06||eb<.06)continue;
            if(!best.verified||count>best.inliers||(count==best.inliers&&rms<best.rms))
                best={left.size(),count,ratio,rms,ea,eb,*h,true};
        }
    }
    return best;
}
}
