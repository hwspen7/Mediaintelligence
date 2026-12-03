#pragma once
#include "professional_media/lossless_jpeg.hpp"
#include "image_processing/native_tiff.hpp"
#include <bit>
#include <functional>

namespace media::dng {
using native_tiff::Page;using native_tiff::Region;
using native_tiff::Limits;using native_tiff::multiply;
struct Entry {unsigned type{};std::uint32_t count{},offset{};std::array<std::byte,4> value{};};
using Directory=std::map<unsigned,Entry>;
// DNG 1.1+ classic TIFF CFA, unsigned 8–16-bit, one sample per pixel,
// uncompressed 8/16-bit or independently compressed SOF3 strips/tiles.
// Deliberately rejects special row/subtile reorderings and other RAW IFDs.
template<class Read,class Sink>
std::uint32_t decode(std::uint64_t length,Read&& input,Sink&& sink,Limits limits={}){
    static_assert(std::endian::native==std::endian::little);
    if(length<8||length>std::min<std::uint64_t>(limits.source_bytes,0xffffffffull)||
        !limits.chunk_bytes||limits.chunk_bytes>4u*1024u*1024u)
        throw std::runtime_error("DNG source exceeds policy");
    const auto read=[&](std::uint64_t at,std::span<std::byte> out){
        if(at>length||out.size()>length-at)throw std::runtime_error("DNG read outside source");
        input(at,out);
    };
    std::array<std::byte,8> header{};read(0,header);
    const bool little=header[0]==std::byte{'I'}&&header[1]==std::byte{'I'};
    if(!little&&!(header[0]==std::byte{'M'}&&header[1]==std::byte{'M'}))
        throw std::runtime_error("Invalid DNG byte order");
    const auto get=[&](std::span<const std::byte> b,std::size_t at,unsigned n){
        return native_tiff::integer(b,at,n,little);
    };
    if(get(header,2,2)!=42)throw std::runtime_error("Classic TIFF DNG required");
    const auto root=static_cast<std::uint32_t>(get(header,4,4));
    const auto values=[&](const Directory& tags,unsigned key,std::uint64_t max_count){
        const auto it=tags.find(key);
        if(it==tags.end())return std::vector<std::uint64_t>{};
        const auto& e=it->second;
        const unsigned bytes=e.type==1?1u:e.type==3?2u:(e.type==4||e.type==13)?4u:0u;
        if(!bytes||!e.count||e.count>max_count)throw std::runtime_error("Invalid DNG integer array");
        std::vector<std::byte> data(static_cast<std::size_t>(e.count)*bytes);
        if(data.size()<=4)std::copy_n(e.value.begin(),data.size(),data.begin());
        else {if(e.offset<8)throw std::runtime_error("Invalid DNG tag offset");read(e.offset,data);}
        std::vector<std::uint64_t> out;out.reserve(e.count);
        for(std::size_t i=0;i<e.count;++i)out.push_back(get(data,i*bytes,bytes));
        return out;
    };
    const auto scalar=[&](const Directory& tags,unsigned key,std::uint64_t fallback){
        const auto v=values(tags,key,1);return v.empty()?fallback:v.front();
    };
    std::vector<std::uint32_t> pending{root};
    std::set<std::uint32_t> seen;
    Directory raw;
    for(std::size_t i=0;i<pending.size();++i){
        if(pending.size()>64||!pending[i]||pending[i]<8||pending[i]%2||!seen.insert(pending[i]).second)
            throw std::runtime_error("Invalid or cyclic DNG IFD tree");
        const auto at=pending[i];
        std::array<std::byte,2> n{};read(at,n);
        const auto count=get(n,0,2);
        if(!count||count>4096)throw std::runtime_error("DNG IFD entry limit");
        std::vector<std::byte> data(static_cast<std::size_t>(count)*12+4);
        read(static_cast<std::uint64_t>(at)+2,data);
        Directory tags;
        for(std::size_t j=0;j<count;++j){
            const auto off=j*12;const auto tag=static_cast<unsigned>(get(data,off,2));
            Entry e{static_cast<unsigned>(get(data,off+2,2)),static_cast<std::uint32_t>(get(data,off+4,4)),
                static_cast<std::uint32_t>(get(data,off+8,4)),{}};
            std::copy_n(data.begin()+static_cast<std::ptrdiff_t>(off+8),4,e.value.begin());
            if(!tag||!e.count||!tags.emplace(tag,e).second)throw std::runtime_error("Invalid DNG IFD tag");
        }
        if(i==0){
            const auto version=values(tags,50706,4);
            if(version.size()!=4||version[0]!=1||version[1]<1)
                throw std::runtime_error("DNG version 1.1 or newer required");
        }
        if(scalar(tags,262,0)==32803&&!(scalar(tags,254,0)&1u)){
            if(!raw.empty())throw std::runtime_error("Ambiguous multiple DNG CFA images");
            raw=tags;
        }
        for(auto child:values(tags,330,64)){
            if(child>0xffffffffu)throw std::runtime_error("Invalid DNG SubIFD");
            pending.push_back(static_cast<std::uint32_t>(child));
        }
        const auto next=get(data,static_cast<std::size_t>(count)*12,4);
        if(next)pending.push_back(static_cast<std::uint32_t>(next));
    }
    if(raw.empty())throw std::runtime_error("Missing DNG CFA image");
    const auto w=scalar(raw,256,0),h=scalar(raw,257,0),bits=scalar(raw,258,0),compression=scalar(raw,259,1);
    const auto orientation=scalar(raw,274,1);
    if(!w||!h||w>limits.dimension||h>limits.dimension||multiply(w,h)>limits.total_pixels||
        bits<8||bits>16||(compression!=1&&compression!=7)||(compression==1&&bits!=8&&bits!=16)||
        scalar(raw,277,1)!=1||scalar(raw,284,1)!=1||scalar(raw,339,1)!=1||
        scalar(raw,317,1)!=1||scalar(raw,266,1)!=1||orientation<1||orientation>8||
        scalar(raw,50975,1)!=1||scalar(raw,52547,1)!=1||raw.contains(347))
        throw std::runtime_error("Unsupported DNG CFA sample layout or compression");
    const auto subtile=values(raw,50974,2);
    if(!subtile.empty()&&(subtile.size()!=2||subtile[0]!=1||subtile[1]!=1))
        throw std::runtime_error("DNG SubTileBlockSize not supported");
    const auto repeat=values(raw,33421,2),pattern=values(raw,33422,256);
    if(repeat.size()!=2||!repeat[0]||!repeat[1]||repeat[0]>16||repeat[1]>16||
        pattern.size()!=repeat[0]*repeat[1])
        throw std::runtime_error("Invalid DNG CFA pattern");
    const bool tiled=raw.contains(324)||raw.contains(325)||raw.contains(322)||raw.contains(323);
    if(tiled&&(raw.contains(273)||raw.contains(279)))throw std::runtime_error("Ambiguous DNG layout");
    const auto bw=tiled?scalar(raw,322,0):w,bh=tiled?scalar(raw,323,0):std::min(h,scalar(raw,278,h));
    if(!bw||!bh||bw>limits.dimension||bh>limits.dimension)
        throw std::runtime_error("Invalid DNG block geometry");
    const auto across=(w+bw-1)/bw,down=(h+bh-1)/bh,blocks=multiply(across,down);
    if(!blocks||blocks>limits.blocks)throw std::runtime_error("DNG block limit");
    const auto offsets=values(raw,tiled?324:273,blocks),counts=values(raw,tiled?325:279,blocks);
    if(offsets.size()!=blocks||counts.size()!=blocks)throw std::runtime_error("Missing DNG block table");
    std::vector<std::pair<std::uint64_t,std::uint64_t>> extents;
    extents.reserve(offsets.size());
    for(std::size_t i=0;i<offsets.size();++i){
        if(offsets[i]<8||offsets[i]>length||!counts[i]||counts[i]>length-offsets[i]||
            counts[i]>32u*1024u*1024u)throw std::runtime_error("DNG encoded block extent");
        extents.emplace_back(offsets[i],offsets[i]+counts[i]);
    }
    std::sort(extents.begin(),extents.end());
    for(std::size_t i=1;i<extents.size();++i)if(extents[i].first<extents[i-1].second)
        throw std::runtime_error("Overlapping DNG encoded blocks");
    // Store decoded code values as native UInt16, not demosaiced or scaled.
    const Page page{0,static_cast<std::uint32_t>(w),static_cast<std::uint32_t>(h),1,16,1,1,
        static_cast<std::uint32_t>(orientation),true,{},0};
    for(std::uint64_t i=0;i<blocks;++i){
        const auto x=(i%across)*bw,y=(i/across)*bh;
        const auto vw=std::min(bw,w-x),vh=std::min(bh,h-y);
        const auto n=multiply(bw,tiled?bh:vh);
        if(!n||n>lossless_jpeg::sample_limit)throw std::runtime_error("DNG decoded block sample limit");
        const auto k=static_cast<std::size_t>(i);
        std::vector<std::byte> encoded(static_cast<std::size_t>(counts[k]));read(offsets[k],encoded);
        std::vector<std::uint16_t> samples;
        if(compression==7){
            auto image=lossless_jpeg::decode(encoded,static_cast<std::size_t>(n));
            if(image.precision>bits)throw std::runtime_error("DNG JPEG precision differs from TIFF");
            samples=std::move(image.samples);
        }else{
            if(encoded.size()!=n*(bits/8))throw std::runtime_error("DNG uncompressed extent mismatch");
            samples.resize(static_cast<std::size_t>(n));
            for(std::size_t j=0;j<samples.size();++j)
                samples[j]=static_cast<std::uint16_t>(get(encoded,j*(bits/8),static_cast<unsigned>(bits/8)));
        }
        const auto stride=vw*2;
        if(stride>limits.chunk_bytes)throw std::runtime_error("DNG decoded row exceeds transport policy");
        const auto rows=std::min<std::uint64_t>(vh,limits.chunk_bytes/stride);
        std::vector<std::uint16_t> visible(static_cast<std::size_t>(rows*vw));
        for(std::uint64_t row=0;row<vh;){
            const auto take=std::min(rows,vh-row);
            for(std::uint64_t j=0;j<take;++j)
                std::copy_n(samples.begin()+static_cast<std::ptrdiff_t>((row+j)*bw),
                    static_cast<std::size_t>(vw),visible.begin()+static_cast<std::ptrdiff_t>(j*vw));
            sink(page,Region{static_cast<std::uint32_t>(x),static_cast<std::uint32_t>(y+row),
                static_cast<std::uint32_t>(vw),static_cast<std::uint32_t>(take)},
                std::as_bytes(std::span<const std::uint16_t>(visible).first(static_cast<std::size_t>(take*vw))));
            row+=take;
        }
    }
    return 1;
}
}
