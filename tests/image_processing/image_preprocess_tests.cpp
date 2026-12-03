#include "image_processing/image_preprocess.hpp"
#include "image_processing/image_detail.hpp"
#include "image_processing/local_geometry.hpp"
#include "perceptual_quality/quality_analysis.hpp"
#include "perceptual_quality/perceptual_reference.hpp"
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
        media::NativeEmbeddingBuilder high_a(2,1),high_b(2,1);
        for(unsigned x=0;x<2;++x){
            high_a.append(x,0,{257./65535.,16385./65535.,65533./65535.});
            high_b.append(x,0,{258./65535.,16386./65535.,65534./65535.});
        }
        const auto ta=high_a.finish(),tb=high_b.finish();
        require(ta!=tb,"Original 16-bit codes must not collide in model preprocessing");
        require(std::abs(ta[0]-expected(257.*255./65535.,0))<1e-6f,"Native area normalization");
        media::NativeEmbeddingBuilder native_fractional(225,1);
        for(unsigned x=0;x<225;++x)native_fractional.append(x,0,{x?1.:0.,x?1.:0.,x?1.:0.});
        const auto native_area=native_fractional.finish();
        require(std::abs(native_area[0]-subpixel[0])<1e-6f&&native_area[1]==subpixel[1],"Native fractional area parity");
        const std::array black_pair{std::byte{0},std::byte{0},std::byte{0},std::byte{0},std::byte{0},std::byte{0}};
        require(media::preprocess_embedding({2,1,black_pair,"integer_sample_space_rgb8",ta})==ta,"Verified tensor dispatch");
        const std::array<double,6> pa{257./65535.,257./65535.,257./65535.,257./65535.,257./65535.,257./65535.};
        const std::array<double,6> pb{258./65535.,258./65535.,258./65535.,258./65535.,258./65535.,258./65535.};
        const media::RgbView va{2,1,black_pair,"precise",{},pa},vb{2,1,black_pair,"precise",{},pb};
        require(media::describe_image(va).regions[0].values!=media::describe_image(vb).regions[0].values,"Native spatial distinction");
        require(media::describe_detail(va).luma!=media::describe_detail(vb).luma,"Native detail distinction");
        require(media::analyze_pixels(va).mean_luma!=media::analyze_pixels(vb).mean_luma,"Native quality distinction");
        require(media::local_detail::plane(va,{}).pixels!=media::local_detail::plane(vb,{}).pixels,"Native geometry plane distinction");
        require(media::preprocess_embedding(va)!=media::preprocess_embedding(vb),"Native tensor distinction");
        // Differences smaller than one Float32 ULP must survive reference analysis.
        std::vector<double> ref_a(16*16,.5),ref_b(16*16,.5+std::ldexp(1.,-30));
        const auto ref=media::compare_luma_quality64(ref_a,ref_b,16,16);
        require(ref.mse>0.&&ref.psnr_db.has_value()&&std::abs(ref.mse-std::ldexp(1.,-60))<1e-30,
            "Float64 reference metric must preserve sub-Float32 distinctions");
        std::stop_source stop;stop.request_stop();
        bool cancelled=false;try{static_cast<void>(media::preprocess_embedding({1,1,pixel},stop.get_token()));}
        catch(const media::Cancelled&){cancelled=true;}require(cancelled,"Cancellation");
        bool rejected=false;try{static_cast<void>(media::preprocess_embedding({8192,8192,pixel}));}
        catch(const std::invalid_argument&){rejected=true;}require(rejected,"Invalid extent");
        std::cout<<"Native RGB preprocessing tests passed.\n";return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
