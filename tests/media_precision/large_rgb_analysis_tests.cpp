#include "image_processing/image_detail.hpp"
#include "image_processing/image_preprocess.hpp"
#include "image_processing/local_geometry.hpp"
#include "perceptual_quality/quality_analysis.hpp"
#include "professional_media/psd_composite.hpp"
#include <iostream>
#include <string_view>

namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void large(){
    constexpr unsigned w=4200,h=3000;
    std::vector<std::byte> data(static_cast<std::size_t>(w)*h*3);
    for(std::size_t i=0;i<data.size();i+=3){
        data[i]=std::byte{24};data[i+1]=std::byte{80};data[i+2]=std::byte{160};
    }
    require(data.size()>media::bmp_ipc_limit,"Fixture must exceed legacy IPC");
    const media::RgbView view{w,h,data};
    const auto image=media::describe_image(view);
    require(image.regions[0].width==w&&image.regions[0].height==h&&
        std::abs(image.regions[0].values[0]-24.f/255.f)<1e-6f&&
        media::compare_images(image,image).similarity==1.,"Large spatial grid oracle");
    const auto detail=media::describe_detail(view);
    const double y=(77.*24+150.*80+29.*160)/(256.*255);
    require(std::abs(detail.luma[0]-y)<1e-6,"Large luma oracle");
    const auto preprocessed=media::preprocess_embedding(view);
    require(preprocessed.size()==media::embedding_input_count&&
        std::abs(preprocessed[0]-(24./255-.48145466)/.26862954)<1e-6,"Large model input oracle");
    const auto local=media::describe_local(view);
    require(local.width==w&&local.height==h&&local.points.empty(),"Large local geometry oracle");
    const auto q=media::analyze_pixels(view);
    require(q.pixels==static_cast<std::uint64_t>(w)*h&&std::abs(q.mean_luma-y)<1e-8&&
        q.laplacian_energy<1e-20,"Large full-resolution quality oracle");
    const auto pyramid=media::analyze_image_pyramid(view);
    require(pyramid[0].noise<1e-10&&pyramid[1].noise<1e-10,"Large quality pyramid oracle");
    require(!media::valid_analysis_geometry(32768,32768)&&!media::valid_analysis_geometry(0,h),
        "Invalid analysis extent");
}
void psd(){
    using Bytes=std::vector<std::byte>;
    const auto fixture=[](bool rle){
        Bytes b;
        const auto put=[&](unsigned value,unsigned count){
            for(unsigned i=count;i>0;--i)b.push_back(static_cast<std::byte>((value>>(8*(i-1)))&255));
        };
        for(char c:std::string_view("8BPS"))put(static_cast<unsigned char>(c),1);
        put(1,2);put(0,4);put(0,2);put(3,2);put(2,4);put(4,4);put(8,2);put(3,2);
        put(0,4);put(0,4);put(0,4);put(rle?1u:0u,2);
        if(rle)for(unsigned i=0;i<6;++i)put(2,2);
        for(unsigned c=0;c<3;++c)for(unsigned y=0;y<2;++y){
            const auto value=c*60+y*7+3;
            if(rle){put(253,1);put(value,1);}
            else for(unsigned x=0;x<4;++x)put(value,1);
        }
        return b;
    };
    for(bool rle:{false,true}){
        auto bytes=fixture(rle);
        const auto read=[&](std::uint64_t at,std::span<std::byte> out){
            require(at<=bytes.size()&&out.size()<=bytes.size()-at,"PSD read outside source");
            std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(at),out.size(),out.begin());
        };
        std::vector<unsigned> pixels;
        const auto sink=[&](const media::native_tiff::Page& p,const media::native_tiff::Region& r,std::span<const std::byte> data){
            require(p.width==4&&p.height==2&&p.channels==3&&p.bits==8&&r.x==0&&r.width==4,"PSD composite geometry");
            for(auto x:data)pixels.push_back(std::to_integer<unsigned>(x));
        };
        require(media::psd::decode(bytes.size(),read,sink)==1,"PSD page count");
        require(pixels.size()==24,"PSD sample count");
        for(unsigned y=0;y<2;++y)for(unsigned x=0;x<4;++x)for(unsigned c=0;c<3;++c)
            require(pixels[(y*4+x)*3+c]==c*60+y*7+3,"PSD planar interleaving oracle");
        const auto original=bytes;
        for(std::size_t n=0;n<original.size();++n){
            bytes.assign(original.begin(),original.begin()+static_cast<std::ptrdiff_t>(n));
            bool rejected=false;
            try{static_cast<void>(media::psd::decode(bytes.size(),read,sink));}
            catch(const std::runtime_error&){rejected=true;}
            require(rejected,"Truncated PSD accepted");
        }
    }
}
}
int main(){
    try{psd();large();std::cout<<"Large RGB downstream and PSD composite precision passed\n";return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
