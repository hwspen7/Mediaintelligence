#include "image_processing/image_preprocess.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace media {
namespace {
constexpr std::array<double,3> native_mean{0.48145466,0.4578275,0.40821073};
constexpr std::array<double,3> native_deviation{0.26862954,0.26130258,0.27577711};
}
NativeEmbeddingBuilder::NativeEmbeddingBuilder(unsigned w,unsigned h)
    :width_(w),height_(h),sums_(embedding_input_count),weights_(embedding_side*embedding_side){
    if(!valid_analysis_geometry(w,h))throw std::invalid_argument("Invalid native embedding geometry");
}
void NativeEmbeddingBuilder::append(unsigned x,unsigned y,const std::array<double,3>& color){
    constexpr unsigned side=embedding_side;
    if(x>=width_||y>=height_||count_>=static_cast<std::uint64_t>(width_)*height_)
        throw std::invalid_argument("Invalid native embedding pixel");
    for(double value:color)if(!std::isfinite(value)||value<0.||value>1.)
        throw std::invalid_argument("Native embedding color outside review range");
    const auto left=x*side,right=(x+1)*side,top=y*side,bottom=(y+1)*side;
    for(unsigned ty=top/height_;ty<(bottom+height_-1)/height_;++ty){
        const auto wy=std::min(bottom,(ty+1)*height_)-std::max(top,ty*height_);
        for(unsigned tx=left/width_;tx<(right+width_-1)/width_;++tx){
            const auto wx=std::min(right,(tx+1)*width_)-std::max(left,tx*width_);
            const auto weight=static_cast<std::uint64_t>(wx)*wy;
            const auto index=static_cast<std::size_t>(ty)*side+tx;
            weights_[index]+=weight;
            for(unsigned c=0;c<3;++c)sums_[c*side*side+index]+=static_cast<double>(weight)*color[c];
        }
    }
    ++count_;
}
std::vector<float> NativeEmbeddingBuilder::finish()const{
    constexpr unsigned side=embedding_side;
    const auto area=static_cast<std::uint64_t>(width_)*height_;
    if(count_!=area)throw std::runtime_error("Incomplete native embedding pixels");
    std::vector<float> result(embedding_input_count);
    for(std::size_t i=0;i<weights_.size();++i){
        if(weights_[i]!=area)throw std::runtime_error("Incomplete native embedding area coverage");
        for(unsigned c=0;c<3;++c){
            const auto j=c*side*side+i;
            const auto value=std::clamp(sums_[j]/static_cast<double>(area),0.,1.);
            result[j]=static_cast<float>((value-native_mean[c])/native_deviation[c]);
        }
    }
    return result;
}
std::vector<float> preprocess_embedding(RgbView image,std::stop_token stop){
    validate_review_rgb(image);
    if(stop.stop_requested())throw Cancelled{};
    if(!image.native_embedding_input.empty()){
        if(image.native_embedding_input.size()!=embedding_input_count)
            throw std::invalid_argument("Invalid native embedding tensor extent");
        for(float value:image.native_embedding_input)
            if(!std::isfinite(value)||std::abs(value)>100.f)throw std::invalid_argument("Invalid native embedding tensor");
        return {image.native_embedding_input.begin(),image.native_embedding_input.end()};
    }
    if(!image.precise_rgb.empty()){
        NativeEmbeddingBuilder builder(image.width,image.height);
        for(unsigned y=0;y<image.height;++y){
            if(stop.stop_requested())throw Cancelled{};
            for(unsigned x=0;x<image.width;++x){
                const auto i=(static_cast<std::size_t>(y)*image.width+x)*3;
                builder.append(x,y,{image.precise_rgb[i],image.precise_rgb[i+1],image.precise_rgb[i+2]});
            }
        }
        return builder.finish();
    }
    constexpr unsigned side=embedding_side;
    constexpr std::array<double,3> mean{0.48145466,0.4578275,0.40821073};
    constexpr std::array<double,3> deviation{0.26862954,0.26130258,0.27577711};
    const auto area=static_cast<double>(image.width)*image.height;
    std::vector<float> result(embedding_input_count);
    for(unsigned y=0;y<side;++y){
        if(stop.stop_requested())throw Cancelled{};
        const auto top=y*image.height,bottom=(y+1)*image.height;
        for(unsigned x=0;x<side;++x){
            const auto left=x*image.width,right=(x+1)*image.width;
            std::array<std::uint64_t,3> sum{};
            // Integer overlap in the scaled coordinate system; exact area
            // weights even when either source dimension is smaller than 224.
            for(unsigned sy=top/side;sy<(bottom+side-1)/side;++sy){
                if(stop.stop_requested())throw Cancelled{};
                const auto wy=std::min(bottom,(sy+1)*side)-std::max(top,sy*side);
                for(unsigned sx=left/side;sx<(right+side-1)/side;++sx){
                    const auto wx=std::min(right,(sx+1)*side)-std::max(left,sx*side);
                    const auto weight=static_cast<std::uint64_t>(wx)*wy;
                    const auto p=(static_cast<std::size_t>(sy)*image.width+sx)*3;
                    for(unsigned c=0;c<3;++c)sum[c]+=weight*std::to_integer<unsigned>(image.pixels[p+c]);
                }
            }
            for(unsigned c=0;c<3;++c){
                const auto normalized=(static_cast<double>(sum[c])/(area*255.0)-mean[c])/deviation[c];
                result[(c*side+y)*side+x]=static_cast<float>(normalized);
            }
        }
    }
    return result;
}
}
