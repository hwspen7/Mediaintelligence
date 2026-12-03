#include "image_processing/visual_features.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace media {
namespace {
constexpr auto side=visual_grid_side;
struct Region{unsigned x,y,w,h;};
void cancel(std::stop_token stop){if(stop.stop_requested())throw Cancelled{};}
void validate(const VisualGrid& grid){
    if(!grid.width||!grid.height||grid.width>8192||grid.height>8192)
        throw std::invalid_argument("Invalid visual grid geometry");
    for(const auto value:grid.values)
        if(!std::isfinite(value)||value<0||value>1)throw std::invalid_argument("Invalid visual grid sample");
}
VisualGrid grid(RgbView view,Region r,std::stop_token stop){
    VisualGrid result{r.w,r.h,{}};
    // Integer area bins. For tiny images replicate the nearest nonempty bin.
    // Accumulators remain bounded by the validated pixel extent.
    for(unsigned gy=0;gy<side;++gy){
        cancel(stop);
        const auto y0=r.y+gy*r.h/side;
        const auto y1=r.y+std::max(gy*r.h/side+1,(gy+1)*r.h/side);
        for(unsigned gx=0;gx<side;++gx){
            const auto x0=r.x+gx*r.w/side;
            const auto x1=r.x+std::max(gx*r.w/side+1,(gx+1)*r.w/side);
            std::array<std::uint64_t,3> sum{};
            for(unsigned y=y0;y<y1;++y){
                cancel(stop);
                for(unsigned x=x0;x<x1;++x){
                    const auto index=(static_cast<std::size_t>(y)*view.width+x)*3;
                    for(unsigned c=0;c<3;++c)sum[c]+=std::to_integer<unsigned>(view.pixels[index+c]);
                }
            }
            const auto denominator=255.0*static_cast<double>(x1-x0)*static_cast<double>(y1-y0);
            for(unsigned c=0;c<3;++c)
                result.values[(gy*side+gx)*3+c]=static_cast<float>(static_cast<double>(sum[c])/denominator);
        }
    }
    return result;
}
double distance(const VisualGrid& a,const VisualGrid& b,unsigned rotation){
    const auto bw=rotation%2?b.height:b.width,bh=rotation%2?b.width:b.height;
    const auto ratio=(static_cast<double>(a.width)*bh)/(static_cast<double>(a.height)*bw);
    // Do not interpret very different aspect ratios as duplicate geometry.
    if(ratio<0.8||ratio>1.25)return 0;
    double error{};
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
        unsigned bx=x,by=y;
        switch(rotation){
            case 1:bx=y;by=side-1-x;break;
            case 2:bx=side-1-x;by=side-1-y;break;
            case 3:bx=side-1-y;by=x;break;
            default:break;
        }
        for(unsigned c=0;c<3;++c){
            const auto d=static_cast<double>(a.values[(y*side+x)*3+c])-b.values[(by*side+bx)*3+c];
            error+=d*d;
        }
    }
    return std::clamp(1-std::sqrt(error/visual_dimensions),0.0,1.0);
}
std::uint64_t frame_step(std::span<const FrameSignature> frames){
    if(frames.empty()||frames.size()>2048)throw std::invalid_argument("Invalid frame count");
    for(const auto& frame:frames)validate(frame.grid);
    if(frames.size()==1)return 0;
    if(frames[1].milliseconds<=frames[0].milliseconds)throw std::invalid_argument("Invalid frame order");
    const auto step=frames[1].milliseconds-frames[0].milliseconds;
    for(std::size_t i=2;i<frames.size();++i)
        if(frames[i].milliseconds<=frames[i-1].milliseconds||frames[i].milliseconds-frames[i-1].milliseconds!=step)
            throw std::invalid_argument("Frames must have uniform increasing timestamps");
    return step;
}
void unit(double value){if(!std::isfinite(value)||value<0||value>1)throw std::invalid_argument("Invalid score");}
double fraction(std::uint64_t a,std::uint64_t b) noexcept{
    const auto denominator=static_cast<double>(a)+static_cast<double>(b);
    return denominator?static_cast<double>(a)/denominator:0;
}
}
ImageSignature describe_image(RgbView view,std::stop_token stop){
    if(!view.width||!view.height||view.width>8192||view.height>8192||
       static_cast<std::uint64_t>(view.width)*view.height*3!=view.pixels.size()||
       view.pixels.size()>bmp_ipc_limit)throw std::invalid_argument("Invalid RGB extent");
    const auto w=view.width,h=view.height,half_w=std::max(1u,w/2),half_h=std::max(1u,h/2);
    const std::array<Region,6> regions{{{0,0,w,h},{(w-half_w)/2,(h-half_h)/2,half_w,half_h},
        {0,0,half_w,half_h},{w-half_w,0,half_w,half_h},
        {0,h-half_h,half_w,half_h},{w-half_w,h-half_h,half_w,half_h}}};
    ImageSignature signature;
    for(std::size_t i=0;i<regions.size();++i)signature.regions[i]=grid(view,regions[i],stop);
    return signature;
}
double compare_grids(const VisualGrid& a,const VisualGrid& b,unsigned rotation){
    if(rotation>3)throw std::invalid_argument("Invalid quarter turn");
    validate(a);validate(b);return distance(a,b,rotation);
}
VisualMatch compare_images(const ImageSignature& a,const ImageSignature& b,bool allow_crop){
    for(const auto& r:a.regions)validate(r);
    for(const auto& r:b.regions)validate(r);
    VisualMatch best;
    const auto count=allow_crop?6u:1u;
    for(unsigned i=0;i<count;++i)for(unsigned j=0;j<count;++j){
        if(i&&j)continue; // Shared small regions do not establish containment.
        for(unsigned rotation=0;rotation<4;++rotation){
            const auto score=distance(a.regions[i],b.regions[j],rotation);
            if(score>best.similarity)best={score,i,j,rotation};
        }
    }
    return best;
}
ClipMatch match_clip(std::span<const FrameSignature> a,std::span<const FrameSignature> b,
    double threshold,std::size_t minimum,std::stop_token stop){
    unit(threshold);
    if(!minimum||minimum>2048)throw std::invalid_argument("Invalid minimum clip length");
    const auto a_step=frame_step(a),b_step=frame_step(b);
    // A singleton has no observable interval; compare it without inventing one.
    if(a_step&&b_step&&a_step!=b_step)throw std::invalid_argument("Frame intervals differ");
    ClipMatch best;
    const auto diagonal=[&](std::size_t i,std::size_t j){
        std::size_t run{};double sum{};
        for(;i<a.size()&&j<b.size();++i,++j){
            cancel(stop);
            const auto score=distance(a[i].grid,b[j].grid,0);
            if(score<threshold||score==0){run=0;sum=0;continue;}
            ++run;sum+=score;
            if(run>=minimum){
                const auto mean=sum/static_cast<double>(run);
                if(run>best.frames||(run==best.frames&&mean>best.mean_similarity))
                    best={i+1-run,j+1-run,run,mean};
            }
        }
    };
    for(std::size_t i=0;i<a.size();++i)diagonal(i,0);
    for(std::size_t j=1;j<b.size();++j)diagonal(0,j);
    return best;
}
double BinaryMetrics::precision() const noexcept{return fraction(true_positive,false_positive);}
double BinaryMetrics::recall() const noexcept{return fraction(true_positive,false_negative);}
double BinaryMetrics::f1() const noexcept{
    const auto p=precision(),r=recall();return p+r?2*p*r/(p+r):0;
}
BinaryMetrics evaluate_scores(std::span<const LabeledScore> observations,double threshold){
    unit(threshold);
    BinaryMetrics result;
    for(const auto& item:observations){
        unit(item.score);
        if(item.score>=threshold){if(item.positive)++result.true_positive;else ++result.false_positive;}
        else if(item.positive)++result.false_negative;else ++result.true_negative;
    }
    return result;
}
}
