#include "professional_media/raw_mosaic.hpp"
#include <iostream>
#include <limits>

namespace {
using namespace media::native_raw;
void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
template<class F>void rejects(F&& f){
    bool failed=false;try{f();}catch(const std::runtime_error&){failed=true;}
    require(failed,"Invalid RAW protocol accepted");
}
}
int main(){
    try{
        Metadata m;
        m.width=4;m.height=3;m.active_width=3;m.active_height=2;m.left=m.top=1;
        m.bits=16;m.format=1;m.filters=9;m.colors=3;
        m.camera_wb={2.f,1.f,1.5f,1.f};m.daylight_wb={2.f,1.f,1.2f,1.f};
        m.black=64;m.white=4095;m.channel_black={1,2,3,4};
        m.black_width=2;m.black_height=2;m.black_pattern={11,12,13,14};
        for(std::size_t i=0;i<m.xtrans.size();++i)m.xtrans[i]=static_cast<std::uint8_t>(i%3);
        std::array<std::byte,512> wire{};
        const auto bytes=write_metadata(wire,m);
        const auto meta=read_metadata(std::span<const std::byte>(wire).first(bytes));
        require(meta.black_pattern==m.black_pattern&&meta.xtrans==m.xtrans&&meta.camera_wb==m.camera_wb,
            "Native RAW metadata changed");
        for(std::size_t n=0;n<bytes;++n)
            rejects([&]{static_cast<void>(read_metadata(std::span<const std::byte>(wire).first(n)));});
        Coverage c;c.initialize(std::span<const std::byte>(wire).first(bytes));
        std::array<std::byte,24> samples{};
        const auto n=write_block(wire,m,{0,3,samples});
        const auto block=c.accept(std::span<const std::byte>(wire).first(n));
        require(block.first_row==0&&block.rows==3&&block.samples.size()==24,"Native RAW row extent");
        rejects([&]{static_cast<void>(c.accept(std::span<const std::byte>(wire).first(n)));});
        std::array<std::byte,footer_bytes> footer{};
        media::wire_write(footer,0,version);media::wire_write(footer,4,3);
        media::wire_write(footer,8,3);media::wire_write(footer,12,1);media::wire_write(footer,16,4);
        c.finish(footer);
        auto bad=m;bad.active_width=4;rejects([&]{validate(bad);});
        bad=m;bad.camera_wb[0]=std::numeric_limits<float>::infinity();rejects([&]{validate(bad);});
        std::cout<<"RAW metadata, row coverage and truncation checks passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
