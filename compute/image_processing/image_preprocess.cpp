#include "image_processing/image_preprocess.hpp"
#include <algorithm>
#include <stdexcept>
namespace media {
std::vector<float> preprocess_embedding(RgbView image,std::stop_token stop){
    if(!image.width||!image.height||image.width>8192||image.height>8192||
       static_cast<std::uint64_t>(image.width)*image.height*3!=image.pixels.size()||
       image.pixels.size()>bmp_ipc_limit)throw std::invalid_argument("Invalid embedding RGB extent");
    if(stop.stop_requested())throw Cancelled{};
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
