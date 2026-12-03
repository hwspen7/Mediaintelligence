#include "image_processing/visual_features.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F>void reject(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,"Invalid visual input accepted");}
using Bytes=std::vector<std::byte>;
Bytes pattern(unsigned side){
    Bytes result(static_cast<std::size_t>(side)*side*3);
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
        const auto p=(static_cast<std::size_t>(y)*side+x)*3;
        result[p]=static_cast<std::byte>((x/4*31u+y/4*17u)%256);
        result[p+1]=static_cast<std::byte>((x/4*5u+y/4*71u)%256);
        result[p+2]=static_cast<std::byte>((x/4*81u+y/4*9u)%256);
    }
    return result;
}
}
int main(){
    try{
        constexpr unsigned n=32;
        const auto original=pattern(n);
        const auto base=media::describe_image({n,n,original});
        require(media::compare_images(base,base).similarity==1,"Self similarity");
        Bytes rotated(original.size()),doubled(original.size()*4),crop(original.size()/4),changed=original;
        for(unsigned y=0;y<n;++y)for(unsigned x=0;x<n;++x)for(unsigned c=0;c<3;++c){
            const auto index=(y*n+x)*3+c;
            rotated[(x*n+(n-1-y))*3+c]=original[index];
            for(unsigned dy=0;dy<2;++dy)for(unsigned dx=0;dx<2;++dx)
                doubled[((2*y+dy)*2*n+2*x+dx)*3+c]=original[index];
            if(x<n/2&&y<n/2)crop[(y*(n/2)+x)*3+c]=original[index];
            changed[index]=static_cast<std::byte>(std::to_integer<unsigned>(original[index])/2);
        }
        require(media::compare_images(base,media::describe_image({n,n,rotated}),false).similarity==1,"Rotation match");
        require(media::compare_images(base,media::describe_image({2*n,2*n,doubled}),false).similarity==1,"Resize match");
        const auto cropped=media::compare_images(base,media::describe_image({n/2,n/2,crop}));
        require(cropped.similarity==1&&cropped.left_region==2,"Crop match");
        require(media::compare_images(base,media::describe_image({n,n,changed}),false).similarity<0.9,"Brightness alteration not distinguished");
        const Bytes white(3,std::byte{255}),black(3,std::byte{0});
        const auto a=media::describe_image({1,1,white}),b=media::describe_image({1,1,black});
        require(media::compare_images(a,b).similarity==0,"Uniform colors conflated");
        reject([&]{static_cast<void>(media::describe_image({n,n,std::span(original).first(1)}));});
        auto bad=base;bad.regions[0].values[0]=std::numeric_limits<float>::quiet_NaN();
        reject([&]{static_cast<void>(media::compare_images(bad,base));});
        std::stop_source stop;stop.request_stop();
        reject([&]{static_cast<void>(media::describe_image({n,n,original},stop.get_token()));});
        const auto p=base.regions[0],q=a.regions[0],z=b.regions[0];
        const std::array<media::FrameSignature,5> left{{{0,z},{1000,p},{2000,q},{3000,p},{4000,z}}};
        const std::array<media::FrameSignature,3> right{{{0,p},{1000,q},{2000,p}}};
        const auto clip=media::match_clip(left,right,0.99,3);
        require(clip.frames==3&&clip.left_start==1&&clip.right_start==0&&clip.mean_similarity==1,"Clip alignment");
        auto irregular=right;irregular[2].milliseconds=2500;
        reject([&]{static_cast<void>(media::match_clip(left,irregular,0.99,3));});
        require(media::match_clip(left,right,0.99,4).frames==0,"Minimum clip length");
        const std::array<media::LabeledScore,4> scores{{{.9,true},{.8,false},{.2,true},{.1,false}}};
        const auto metrics=media::evaluate_scores(scores,.5);
        require(metrics.true_positive==1&&metrics.false_positive==1&&metrics.true_negative==1&&metrics.false_negative==1&&metrics.f1()==.5,"Evaluation metrics");
        std::cout<<"Visual grid, rotation, crop, temporal alignment and metrics tests passed.\n";return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
