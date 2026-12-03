#pragma once
#include "image_processing/visual_features.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace media {
inline constexpr unsigned detail_side=32;
struct ImageDetail {
    std::array<float,detail_side*detail_side> luma{};
};
inline ImageDetail describe_detail(RgbView image,std::stop_token stop={}){
    if(!image.width||!image.height||image.width>8192||image.height>8192||
       static_cast<std::uint64_t>(image.width)*image.height*3!=image.pixels.size()||
       image.pixels.size()>bmp_ipc_limit)throw std::invalid_argument("Invalid detail image");
    ImageDetail result;
    for(unsigned gy=0;gy<detail_side;++gy){
        if(stop.stop_requested())throw Cancelled{};
        const auto y0=gy*image.height/detail_side;
        const auto y1=std::max(y0+1,(gy+1)*image.height/detail_side);
        for(unsigned gx=0;gx<detail_side;++gx){
            const auto x0=gx*image.width/detail_side;
            const auto x1=std::max(x0+1,(gx+1)*image.width/detail_side);
            std::uint64_t sum{};
            for(unsigned y=y0;y<y1;++y)for(unsigned x=x0;x<x1;++x){
                const auto p=(static_cast<std::size_t>(y)*image.width+x)*3;
                sum+=77u*std::to_integer<unsigned>(image.pixels[p])+
                    150u*std::to_integer<unsigned>(image.pixels[p+1])+
                    29u*std::to_integer<unsigned>(image.pixels[p+2]);
            }
            const auto n=static_cast<double>(x1-x0)*static_cast<double>(y1-y0);
            result.luma[gy*detail_side+gx]=static_cast<float>(static_cast<double>(sum)/(n*256*255));
        }
    }
    return result;
}
struct DetailEvidence {double luma_similarity{},gradient_cosine{};bool informative{};};
// Use the same rotation as the full-image spatial oracle. Gradients retain
// signed direction: equal low-resolution RGB averages alone cannot pass.
inline DetailEvidence compare_detail(const ImageDetail& a,const ImageDetail& b,unsigned turn){
    if(turn>3)throw std::invalid_argument("Invalid detail rotation");
    for(const auto* grid:{&a,&b})for(float v:grid->luma)
        if(!std::isfinite(v)||v<0||v>1)throw std::invalid_argument("Invalid detail value");
    const auto at=[&](unsigned x,unsigned y){
        constexpr auto last=detail_side-1;
        switch(turn){
            case 1:return static_cast<double>(b.luma[(last-x)*detail_side+y]);
            case 2:return static_cast<double>(b.luma[(last-y)*detail_side+last-x]);
            case 3:return static_cast<double>(b.luma[x*detail_side+last-y]);
            default:return static_cast<double>(b.luma[y*detail_side+x]);
        }
    };
    const auto left=[&](unsigned x,unsigned y){return static_cast<double>(a.luma[y*detail_side+x]);};
    double error{},aa{},bb{},ab{};
    for(unsigned y=0;y<detail_side;++y)for(unsigned x=0;x<detail_side;++x){
        const auto delta=left(x,y)-at(x,y);error+=delta*delta;
        const auto add=[&](unsigned nx,unsigned ny){
            const auto da=left(nx,ny)-left(x,y),db=at(nx,ny)-at(x,y);
            aa+=da*da;bb+=db*db;ab+=da*db;
        };
        if(x+1<detail_side)add(x+1,y);
        if(y+1<detail_side)add(x,y+1);
    }
    const bool informative=aa>=.1&&bb>=.1;
    return {std::clamp(1-std::sqrt(error/(detail_side*detail_side)),0.,1.),
        informative?std::clamp(ab/std::sqrt(aa*bb),-1.,1.):0.,informative};
}
}
