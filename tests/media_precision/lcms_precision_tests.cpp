#include "color_management/lcms_transform.hpp"
#include "image_processing/high_precision_color.hpp"
#include <iostream>
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
}
int main(){
    try{
        cmsCIExyY white{};require(cmsWhitePointFromTemp(&white,6504),"D65 white point");
        const cmsCIExyYTRIPLE primaries{{.64,.33,1.},{.30,.60,1.},{.15,.06,1.}};
        auto* linear=cmsBuildGamma(nullptr,1.);require(linear!=nullptr,"Linear gamma");
        cmsToneCurve* curves[]{linear,linear,linear};
        auto profile=cmsCreateRGBProfile(&white,&primaries,curves);
        cmsFreeToneCurve(linear);require(profile!=nullptr,"Create independent linear RGB ICC");
        struct Close{cmsHPROFILE p;~Close(){cmsCloseProfile(p);}} guard{profile};
        for(double version:{2.1,4.3}){
            cmsSetProfileVersion(profile,version);
            cmsUInt32Number bytes=0;require(cmsSaveProfileToMem(profile,nullptr,&bytes),"ICC serialized size");
            std::vector<std::byte> payload(bytes);require(cmsSaveProfileToMem(profile,payload.data(),&bytes),"Serialize ICC");
            media::color::LcmsTransform transform(payload,media::color::Model::rgb);
            const std::array<std::uint16_t,9> in{0,0,0,32768,32768,32768,65535,65535,65535};
            std::array<double,9> out{};transform.convert(in,out);
            const auto midpoint=1.055*std::pow(32768./65535.,1./2.4)-.055;
            for(unsigned c=0;c<3;++c)
                require(std::abs(out[c])<.001&&std::abs(out[3+c]-midpoint)<.002&&std::abs(out[6+c]-1.)<.002,
                    "ICC linear-to-sRGB independent analytical oracle");
            bool rejected=false;
            try{media::color::LcmsTransform wrong(payload,media::color::Model::gray);}
            catch(const std::invalid_argument&){rejected=true;}
            require(rejected,"Incorrect device color model accepted");
        }
        std::cout<<"ICC v2/v4 double precision transform passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
