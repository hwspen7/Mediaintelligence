#pragma once
#include "image_processing/image_detail.hpp"
namespace media {
// Low-resolution natural-statistics descriptors for a trained preference
// model. No analytic MOS or BRISQUE/NIQE equivalence is asserted.
struct NaturalStatistics {
    std::array<double,6> values{};
};
inline NaturalStatistics natural_statistics(const ImageDetail& image){
    for(float x:image.luma)if(!std::isfinite(x)||x<0||x>1)throw std::invalid_argument("Invalid natural statistic sample");
    NaturalStatistics out;
    for(unsigned scale=0;scale<2;++scale){
        const unsigned side=32u>>scale,step=1u<<scale;
        std::array<double,32*32> gray{},normalized{};
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
            double sum{};
            for(unsigned dy=0;dy<step;++dy)for(unsigned dx=0;dx<step;++dx)
                sum+=image.luma[(y*step+dy)*32+x*step+dx];
            gray[y*side+x]=sum/static_cast<double>(step*step);
        }
        double second{},fourth{},cross{},absolute{};std::size_t count{},pairs{};
        for(unsigned y=1;y+1<side;++y)for(unsigned x=1;x+1<side;++x){
            double mean{},sq{};
            for(unsigned yy=y-1;yy<=y+1;++yy)for(unsigned xx=x-1;xx<=x+1;++xx){
                const auto v=gray[yy*side+xx];mean+=v;sq+=v*v;
            }
            mean/=9;sq/=9;
            const auto v=(gray[y*side+x]-mean)/(std::sqrt(std::max(0.,sq-mean*mean))+1./255.);
            normalized[y*side+x]=v;second+=v*v;fourth+=v*v*v*v;absolute+=std::abs(v);++count;
            if(x>1){cross+=v*normalized[y*side+x-1];++pairs;}
            if(y>1){cross+=v*normalized[(y-1)*side+x];++pairs;}
        }
        const auto variance=second/static_cast<double>(count);
        out.values[scale*3]=std::clamp(variance/8.,0.,1.);
        out.values[scale*3+1]=variance>1e-12?std::clamp((fourth/static_cast<double>(count))/(variance*variance)/32.,0.,1.):0.;
        out.values[scale*3+2]=variance>1e-12?std::clamp((cross/static_cast<double>(pairs))/variance*.5+.5,0.,1.):.5;
        static_cast<void>(absolute);
    }
    return out;
}
}
