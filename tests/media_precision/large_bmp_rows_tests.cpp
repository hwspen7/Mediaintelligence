#include "professional_media/large_bmp_rows.hpp"
#include <array>
#include <iostream>

namespace {
void require(bool yes,const char* why){if(!yes)throw std::runtime_error(why);}
bool valid(unsigned w,unsigned h){return w&&h&&w<=32768&&h<=32768&&static_cast<std::uint64_t>(w)*h<=64ull*1024*1024;}
std::array<std::byte,3> color(unsigned x,unsigned y){return {static_cast<std::byte>((x+7*y)&255),static_cast<std::byte>((3*x+y)&255),static_cast<std::byte>((5*x+11*y)&255)};}
void exercise(bool top,unsigned w,unsigned h,bool dib=false){
    const auto stride=(static_cast<std::size_t>(w)*3+3)&~std::size_t{3};
    std::vector<std::byte> in(54+stride*h);
    const auto put=[&](unsigned at,std::uint32_t v,unsigned n){for(unsigned i=0;i<n;++i)in[at+i]=static_cast<std::byte>((v>>(8*i))&255);};
    put(0,0x4d42,2);put(2,static_cast<unsigned>(in.size()),4);put(10,54,4);put(14,40,4);
    put(18,w,4);put(22,top?0u-h:h,4);put(26,1,2);put(28,24,2);put(34,static_cast<unsigned>(stride*h),4);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        const auto c=color(x,y);const auto pos=54+static_cast<std::size_t>(top?y:h-1-y)*stride+x*3;
        in[pos]=c[2];in[pos+1]=c[1];in[pos+2]=c[0];
    }
    const auto encoded=std::span<const std::byte>(in).subspan(dib?14u:0u);
    unsigned next=0;std::size_t blocks=0;
    media::large_bmp::decode(encoded,4u*1024u*1024u,valid,[&](unsigned ww,unsigned hh,unsigned y,unsigned rows,std::span<const std::byte> b){
        require(ww==w&&hh==h&&y==next&&b.size()==static_cast<std::size_t>(w)*rows*3&&b.size()<=4u*1024u*1024u,"Band geometry");
        for(unsigned j=0;j<rows;++j)for(unsigned x=0;x<w;++x){const auto c=color(x,y+j);const auto pos=(static_cast<std::size_t>(j)*w+x)*3;
            for(unsigned k=0;k<3;++k)require(b[pos+k]==c[k],"Pixel mismatch");}
        next+=rows;++blocks;
    });
    require(next==h&&blocks>0,"Incomplete raster");
    for(auto bad:{std::size_t{dib?39u:53u},encoded.size()-1}){
        bool rejected=false;
        try{media::large_bmp::decode(encoded.first(bad),4u*1024u*1024u,valid,[](auto...){throw std::logic_error("Unexpected output");});}
        catch(const std::runtime_error&){rejected=true;}
        require(rejected,"Truncation accepted");
    }
    std::cout<<w<<'x'<<h<<" top="<<top<<" encoded="<<in.size()<<" blocks="<<blocks<<" PASS\n";
}
}
int main(){try{exercise(false,4201,3000);exercise(true,8000,6000);exercise(true,32768,3);exercise(false,33,17,true);exercise(true,4201,3000,true);std::cout<<"All large BMP row oracles passed\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
