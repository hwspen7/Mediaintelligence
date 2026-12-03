#include "image_processing/image_preprocess.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
float expected(double value,unsigned channel){
    constexpr std::array<double,3> means{0.48145466,0.4578275,0.40821073};
    constexpr std::array<double,3> deviations{0.26862954,0.26130258,0.27577711};
    return static_cast<float>((value/255.0-means[channel])/deviations[channel]);
}
}
int main(){
    try{
        const std::array pixel{std::byte{11},std::byte{127},std::byte{240}};
        const auto flat=media::preprocess_embedding({1,1,pixel});
        require(flat.size()==media::embedding_input_count,"Tensor shape");
        for(unsigned c=0;c<3;++c)for(unsigned i=0;i<224*224;++i)
            require(flat[c*224*224+i]==expected(std::to_integer<unsigned>(pixel[c]),c),"Constant/channel parity");
        std::vector<std::byte> striped(448*224*3);
        for(unsigned y=0;y<224;++y)for(unsigned x=0;x<448;++x)
            for(unsigned c=0;c<3;++c)striped[(y*448+x)*3+c]=static_cast<std::byte>(x%2?255:0);
        const auto average=media::preprocess_embedding({448,224,striped});
        for(unsigned c=0;c<3;++c)for(unsigned i=0;i<224*224;++i)
            require(average[c*224*224+i]==expected(127.5,c),"Exact antialiasing average");
        const std::array pair{std::byte{0},std::byte{0},std::byte{0},std::byte{255},std::byte{255},std::byte{255}};
        const auto split=media::preprocess_embedding({2,1,pair});
        require(split[111]==expected(0,0)&&split[112]==expected(255,0),"Upscale split");
        // Fractional source boundary: first target cell spans 225/224
        // source pixels, of which 1/224 is the white neighbor.
        std::vector<std::byte> fractional(225*3,std::byte{255});
        fractional[0]=fractional[1]=fractional[2]=std::byte{0};
        const auto subpixel=media::preprocess_embedding({225,1,fractional});
        require(std::abs(subpixel[0]-expected(255.0/225.0,0))<1e-6f,"Fractional area weighting");
        require(subpixel[1]==expected(255,0),"Fractional neighboring bin");
        std::stop_source stop;stop.request_stop();
        bool cancelled=false;try{static_cast<void>(media::preprocess_embedding({1,1,pixel},stop.get_token()));}
        catch(const media::Cancelled&){cancelled=true;}require(cancelled,"Cancellation");
        bool rejected=false;try{static_cast<void>(media::preprocess_embedding({8192,8192,pixel}));}
        catch(const std::invalid_argument&){rejected=true;}require(rejected,"Invalid extent");
        std::cout<<"Native RGB preprocessing tests passed.\n";return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
