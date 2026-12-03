#include "professional_media/float_raster.hpp"
#include "perceptual_quality/native_tiff_statistics.hpp"
#include <iostream>
#include <cstring>
#include <memory>

namespace {
using Bytes=std::vector<std::byte>;
using namespace media::native_tiff;
void require(bool v,const char* s){if(!v)throw std::runtime_error(s);}
Bytes bytes(std::string_view v){return {reinterpret_cast<const std::byte*>(v.data()),reinterpret_cast<const std::byte*>(v.data()+v.size())};}
void add(Bytes& b,unsigned v){b.push_back(static_cast<std::byte>(v&255u));}
void append(Bytes& b,std::initializer_list<unsigned> values){for(auto v:values)add(b,v);}
void floating(Bytes& b,float v,bool little){
    const auto n=std::bit_cast<std::uint32_t>(v);
    for(unsigned i=0;i<4;++i)add(b,n>>(8*(little?i:3-i)));
}
template<class F>PageStatistics test(const Bytes& b,F&& decode,std::vector<double>& values){
    std::unique_ptr<StatisticsBuilder> stats;
    const auto read=[&](std::uint64_t at,std::span<std::byte> out){
        require(at<=b.size()&&out.size()<=b.size()-at,"Out of bounds fixture read");
        std::copy_n(b.begin()+static_cast<std::ptrdiff_t>(at),out.size(),out.begin());
    };
    const auto sink=[&](const Page& p,const Region& r,std::span<const std::byte> data){
        if(!stats)stats=std::make_unique<StatisticsBuilder>(p);
        stats->append({p,r,data});
        for(std::size_t i=0;i<data.size();i+=8)values.push_back(sample_value(data.subspan(i,8),p));
    };
    require(decode(b.size(),read,sink)==1&&stats!=nullptr,"Missing floating raster");
    return stats->finish();
}
template<class F>void rejects(F&& f){
    bool failed=false;try{f();}catch(const std::runtime_error&){failed=true;}
    require(failed,"Malformed floating raster accepted");
}
void pfm(){
    const auto decoder=[](auto n,auto&& read,auto&& sink){return media::float_raster::pfm(n,read,sink);};
    for(bool little:{false,true})for(bool rgb:{false,true}){
        auto data=bytes(std::string(rgb?"PF\n":"Pf\n")+"# comment\n2 2\n"+(little?"-2.0\n":"2.0\n"));
        const unsigned c=rgb?3u:1u;
        for(float v:{3.f,4.f,-1.f,.5f})for(unsigned k=0;k<c;++k)floating(data,v+static_cast<float>(k),little);
        std::vector<double> out,expected;
        for(double v:{-1.,.5,3.,4.})for(unsigned k=0;k<c;++k)expected.push_back(2*(v+k));
        const auto stats=test(data,decoder,out);
        require(out==expected&&stats.page.channels==c&&stats.page.bits==64&&stats.page.orientation==1,
            "PFM endian scale orientation oracle");
        for(std::size_t i=0;i<data.size();++i)
            rejects([&]{std::vector<double> v;static_cast<void>(test(Bytes(data.begin(),data.begin()+static_cast<std::ptrdiff_t>(i)),decoder,v));});
    }
    auto nonfinite=bytes("Pf\n2 1\n-1\n");
    floating(nonfinite,std::numeric_limits<float>::infinity(),true);
    floating(nonfinite,std::numeric_limits<float>::quiet_NaN(),true);
    std::vector<double> out;
    const auto stats=test(nonfinite,decoder,out);
    require(stats.channel[0].finite==0&&stats.channel[0].positive_infinity==1&&stats.channel[0].nan==1,
        "PFM nonfinite evidence");
}
void rgbe(){
    const auto decoder=[](auto n,auto&& read,auto&& sink){return media::float_raster::rgbe(n,read,sink);};
    const std::array<std::string_view,8> orientations{"-Y 1 +X 8","-Y 1 -X 8","+Y 1 -X 8","+Y 1 +X 8",
        "+X 1 -Y 8","-X 1 -Y 8","-X 1 +Y 8","+X 1 +Y 8"};
    for(unsigned i=0;i<orientations.size();++i){
        auto data=bytes(std::string("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n")+std::string(orientations[i])+"\n");
        append(data,{2,2,0,8,136,128,136,64,8,1,2,3,4,5,6,7,8,136,140});
        std::vector<double> out;
        const auto stats=test(data,decoder,out);
        require(stats.page.orientation==i+1&&stats.pixels==8&&out[0]==128.5*16&&
            out[1]==64.5*16&&out[2]==1.5*16&&out[23]==8.5*16,"RGBE RLE and orientation oracle");
        for(std::size_t n=0;n<data.size();++n)
            rejects([&]{std::vector<double> v;static_cast<void>(test(Bytes(data.begin(),data.begin()+static_cast<std::ptrdiff_t>(n)),decoder,v));});
    }
    auto old=bytes("#?RGBE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 4\n");
    append(old,{128,64,32,128,1,1,1,2,0,0,0,0});
    std::vector<double> out;const auto stats=test(old,decoder,out);
    require(stats.pixels==4&&out[0]==128.5/256&&out[6]==out[0]&&out[9]==0.,"Old RGBE repeat oracle");
    old.push_back(std::byte{0});rejects([&]{std::vector<double> v;static_cast<void>(test(old,decoder,v));});
}
}
int main(){
    try{pfm();rgbe();std::cout<<"PFM and RGBE native precision, orientation, RLE and truncation passed\n";return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
