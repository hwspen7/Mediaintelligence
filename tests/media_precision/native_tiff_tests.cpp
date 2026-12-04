#include "perceptual_quality/native_tiff_statistics.hpp"
#include <iostream>
#include <memory>

namespace {
using B=std::vector<std::byte>;
using namespace media::native_tiff;
void require(bool yes,const char* message){if(!yes)throw std::runtime_error(message);}
void put(B& bytes,std::uint64_t value,unsigned n,bool little){
    for(unsigned i=0;i<n;++i){
        const auto shift=little?i:n-1-i;
        bytes.push_back(static_cast<std::byte>((value>>(8*shift))&255u));
    }
}
B fixture(bool big,bool little,bool tiled){
    const unsigned width=tiled?17u:2u,height=width;
    const unsigned pointer=big?8u:4u,entry_size=big?20u:12u;
    const unsigned count=tiled?11u:10u,head=big?16u:8u;
    const auto after=static_cast<std::uint64_t>(head+(big?8u:2u)+count*entry_size+pointer);
    const unsigned tile_count=tiled?4u:1u;
    const auto block_bytes=static_cast<std::uint64_t>(tiled?16u*16u*8u:2u*2u*8u);
    const auto data_offset=after+(tiled?tile_count*pointer*2u:0u);
    B b;
    put(b,little?'I':'M',1,little);put(b,little?'I':'M',1,little);
    put(b,big?43u:42u,2,little);
    if(big){put(b,8,2,little);put(b,0,2,little);}
    put(b,head,pointer,little);put(b,count,big?8u:2u,little);
    const auto entry=[&](unsigned tag,unsigned type,std::uint64_t n,std::uint64_t value,bool external=false){
        put(b,tag,2,little);put(b,type,2,little);put(b,n,big?8u:4u,little);
        const unsigned size=external?pointer:type==3?2u:type==4?4u:8u;
        put(b,value,size,little);for(unsigned i=size;i<pointer;++i)put(b,0,1,little);
    };
    entry(256,4,1,width);entry(257,4,1,height);entry(258,3,1,64);
    entry(259,3,1,1);entry(262,3,1,1);
    if(!tiled)entry(273,big?16u:4u,1,data_offset);
    entry(277,3,1,1);
    if(!tiled){entry(278,4,1,height);entry(279,big?16u:4u,1,block_bytes);}
    else{
        entry(322,4,1,16);entry(323,4,1,16);
        entry(324,big?16u:4u,tile_count,after,true);
        entry(325,big?16u:4u,tile_count,after+tile_count*pointer,true);
    }
    entry(339,3,1,3);put(b,0,pointer,little);
    require(b.size()==after,"Fixture directory length");
    if(tiled){
        for(unsigned k=0;k<tile_count;++k)put(b,data_offset+k*block_bytes,pointer,little);
        for(unsigned k=0;k<tile_count;++k)put(b,block_bytes,pointer,little);
    }
    require(b.size()==data_offset,"Fixture pixel offset");
    for(unsigned k=0;k<tile_count;++k){
        const unsigned side=tiled?16u:2u;
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
            const unsigned gx=(k%2)*side+x,gy=(k/2)*side+y;
            const double value=tiled?(gx<width&&gy<height?static_cast<double>(gy*width+gx):0.):
                1.+static_cast<double>(y*2+x)*std::ldexp(1.,-40);
            put(b,std::bit_cast<std::uint64_t>(value),8,little);
        }
    }
    return b;
}
PageStatistics analyze(const B& b){
    const auto read=[&](std::uint64_t at,std::span<std::byte> out){
        if(at>b.size()||out.size()>b.size()-at)throw std::runtime_error("Fixture read extent");
        std::copy_n(b.begin()+static_cast<std::ptrdiff_t>(at),out.size(),out.begin());
    };
    std::unique_ptr<StatisticsBuilder> builder;
    Coverage coverage;
    Limits limits;limits.chunk_bytes=256;
    std::vector<std::byte> raw(block_header+limits.chunk_bytes);
    const auto count=decode(b.size(),read,[&](const Page& p,const Region& r,auto bytes){
        const auto n=write_block(raw,p,r,bytes);
        const auto block=read_block(std::span<const std::byte>(raw).first(n));
        coverage.accept(block);
        if(!builder)builder=std::make_unique<StatisticsBuilder>(p);
        builder->append(block);
    },limits);
    std::array<std::byte,footer_bytes> footer{};
    media::wire_write(footer,0,version);media::wire_write(footer,4,2);
    media::wire_write(footer,8,count);media::wire_write(footer,12,coverage.chunks());
    coverage.finish(footer);
    require(count==1&&builder!=nullptr,"Fixture page count");
    return builder->finish();
}
}
int main(){
    try{
        {
            std::array<std::byte,request_bytes> request{};
            media::wire_write(request,0,version);
            for(std::uint32_t codec=0;codec<=max_codec;++codec){
                media::wire_write(request,20,codec);
                require(valid_codec(codec)&&valid_request(request),"Supported native codec request rejected");
            }
            require(scaled_webp_codec==22&&scaled_wic_codec==23,"Scaled codec wire IDs changed");
            media::wire_write(request,20,max_codec+1);
            require(!valid_codec(max_codec+1)&&!valid_request(request),"Unknown codec accepted");
            media::wire_write(request,20,scaled_webp_codec);
            require(!valid_request(std::span<const std::byte>(request).first(request_bytes-1)),"Truncated request accepted");
            media::wire_write(request,0,version+1);
            require(!valid_request(request),"Unknown protocol version accepted");
        }
        {
            const Page p{0,1,1,4,64,3,2,1,true,{2},1,ColorDomain::icc_srgb};
            const std::array<double,4> samples{.125,.5,.75,.5};
            std::array<std::byte,block_header+sizeof(samples)> raw{};
            const auto n=write_block(raw,p,{0,0,1,1},std::as_bytes(std::span(samples)));
            const auto block=read_block(std::span<const std::byte>(raw).first(n));
            require(same_page(p,block.page)&&block.page.color_domain==ColorDomain::icc_srgb,"Managed provenance round trip");
            media::wire_write(raw,80,7);
            bool invalid=false;
            try{static_cast<void>(read_block(raw));}catch(const std::runtime_error&){invalid=true;}
            require(invalid,"Unknown color domain rejected");
            media::wire_write(raw,80,1);media::wire_write(raw,24,32);
            invalid=false;
            try{static_cast<void>(read_block(raw));}catch(const std::runtime_error&){invalid=true;}
            require(invalid,"Managed transport precision downgrade rejected");
        }
        for(bool big:{false,true})for(bool little:{false,true}){
            const auto result=analyze(fixture(big,little,false));
            const auto d=std::ldexp(1.,-40);
            const auto& s=result.channel[0];
            require(result.pixels==4&&result.bytes==32&&result.page.bits==64&&
                s.minimum==1.&&s.maximum==1.+3*d&&s.mean==1.+1.5*d&&
                std::abs(s.variance-1.25*d*d)<1e-35&&s.horizontal_mean_absolute_difference==d&&
                s.vertical_mean_absolute_difference==2*d,"Native Float64 strip precision");
            const auto tiles=analyze(fixture(big,little,true));
            const auto& t=tiles.channel[0];
            require(tiles.pixels==289&&tiles.bytes==289*8&&t.finite==289&&t.minimum==0&&
                t.maximum==288&&std::abs(t.mean-144.)<1e-10&&
                t.horizontal_pairs==272&&t.vertical_pairs==272&&
                t.horizontal_mean_absolute_difference==1.&&t.vertical_mean_absolute_difference==17.,
                "Native Float64 edge tile coverage and cross-tile edges");
        }
        auto broken=fixture(true,true,true);broken.pop_back();
        bool rejected=false;
        try{static_cast<void>(analyze(broken));}catch(const std::runtime_error&){rejected=true;}
        require(rejected,"Truncated TIFF tile accepted");
        std::cout<<"Native TIFF and BigTIFF precision tests passed\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
