#include "color_management/icc_profile.hpp"
#include "professional_media/exr_blocks.hpp"
#include <iostream>

namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void rejects(F&& f){
    bool rejected=false;
    try{f();}catch(const std::runtime_error&){rejected=true;}
    require(rejected,"Malformed precision evidence accepted");
}
void be(std::span<std::byte> b,std::size_t at,std::uint32_t n){
    for(unsigned i=0;i<4;++i)b[at+i]=static_cast<std::byte>((n>>(24-8*i))&255u);
}
void sig(std::span<std::byte> b,std::size_t at,std::string_view value){
    for(std::size_t i=0;i<value.size();++i)b[at+i]=static_cast<std::byte>(value[i]);
}
void icc(){
    std::vector<std::byte> p(160);
    be(p,0,160);p[8]=std::byte{4};
    sig(p,12,"mntr");sig(p,16,"RGB ");sig(p,20,"XYZ ");sig(p,36,"acsp");
    be(p,128,1);sig(p,132,"wtpt");be(p,136,144);be(p,140,16);sig(p,144,"XYZ ");
    require(media::color::validate_icc(p).major==4,"ICC v4 envelope");
    p[8]=std::byte{2};require(media::color::validate_icc(p).major==2,"ICC v2 envelope");
    auto bad=p;be(bad,136,132);rejects([&]{static_cast<void>(media::color::validate_icc(bad));});
    bad=p;be(bad,140,0xffffffffu);rejects([&]{static_cast<void>(media::color::validate_icc(bad));});
    bad=p;bad[151]=std::byte{1};rejects([&]{static_cast<void>(media::color::validate_icc(bad));});
    const std::array<std::array<unsigned,6>,8> expected{{
        {{0,1,2,3,4,5}},{{2,1,0,5,4,3}},{{5,4,3,2,1,0}},{{3,4,5,0,1,2}},
        {{0,3,1,4,2,5}},{{3,0,4,1,5,2}},{{5,2,4,1,3,0}},{{2,5,1,4,0,3}}}};
    for(unsigned o=1;o<=8;++o){
        const auto size=media::color::oriented_geometry(3,2,o);
        unsigned i=0;
        for(unsigned y=0;y<size.height;++y)for(unsigned x=0;x<size.width;++x){
            const auto pxy=media::color::source_coordinate(x,y,3,2,o);
            require(pxy[1]*3+pxy[0]==expected[o-1][i++],"EXIF orientation oracle");
        }
    }
}
void exr(){
    using namespace media::native_exr;
    Chunk flat{0,0,1,0,0,0,-3,7,2,1,1};
    std::array<std::byte,4> half{std::byte{0},std::byte{0x3c},std::byte{0},std::byte{0x40}};
    std::vector<std::byte> wire(256);
    Coverage coverage;
    const auto push=[&](const Block& b){
        const auto n=write_block(wire,b);
        coverage.accept(read_block(std::span<const std::byte>(wire).first(n)));
    };
    push({flat,0,1,1,1,2,1,2,"R",half});
    Chunk deep{1,0,1,3,1,1,0,0,2,1,2};
    std::array<std::byte,8> counts{};media::wire_write(counts,0,0);media::wire_write(counts,4,2);
    push({deep,count_channel,counts_type,1,1,2,1,2,{},counts});
    push({deep,0,1,1,1,2,1,2,"A",half});
    std::array<std::byte,8> z{};
    push({deep,1,2,1,1,2,1,2,"Z",z});
    std::array<std::byte,footer_bytes> footer{};
    media::wire_write(footer,0,version);media::wire_write(footer,4,2);
    media::wire_write(footer,8,2);media::wire_write(footer,12,2);media::wire_write(footer,16,4);
    const auto summary=coverage.finish(footer);
    require(summary.parts==2&&summary.chunks==2&&summary.records==4,"EXR deep multipart coverage");
    Coverage bad;
    rejects([&]{bad.accept({deep,0,1,1,1,2,1,2,"A",half});});
    rejects([&]{static_cast<void>(write_block(wire,{flat,0,1,1,1,2,1,3,"R",half}));});
}
}
int main(){
    try{icc();exr();std::cout<<"ICC orientation and native EXR protocol passed\n";return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
