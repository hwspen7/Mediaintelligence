#pragma once
#include "image_processing/native_tiff.hpp"
#include <cstring>

namespace media::psd {
using native_tiff::Page;using native_tiff::Region;using native_tiff::Limits;
using native_tiff::integer;using native_tiff::multiply;
// PSD v1 merged composite. Never render the layer graph or execute resources.
// Raw and PackBits rows retain original 8/16-bit integer or 32-bit float
// sample bytes, in their declared big-endian representation.
inline void packbits(std::span<const std::byte> in,std::span<std::byte> out){
    std::size_t i=0,j=0;
    while(i<in.size()){
        const auto code=std::to_integer<unsigned>(in[i++]);
        if(code==128)continue;
        const auto n=code<128?code+1:257-code;
        if(n>out.size()-j)throw std::runtime_error("PSD PackBits row overflow");
        if(code<128){
            if(n>in.size()-i)throw std::runtime_error("Truncated PSD literal");
            std::copy_n(in.begin()+static_cast<std::ptrdiff_t>(i),n,out.begin()+static_cast<std::ptrdiff_t>(j));
            i+=n;
        }else{
            if(i==in.size())throw std::runtime_error("Truncated PSD repeat");
            std::fill_n(out.begin()+static_cast<std::ptrdiff_t>(j),n,in[i++]);
        }
        j+=n;
    }
    if(j!=out.size())throw std::runtime_error("Incomplete PSD PackBits row");
}
template<class Read,class Sink>
std::uint32_t decode(std::uint64_t length,Read&& input,Sink&& sink,Limits limits={}){
    if(length<40||length>limits.source_bytes||!limits.chunk_bytes||limits.chunk_bytes>4u*1024u*1024u)
        throw std::runtime_error("PSD source or budget invalid");
    const auto read=[&](std::uint64_t at,std::span<std::byte> bytes){
        if(at>length||bytes.size()>length-at)throw std::runtime_error("PSD read outside source");
        input(at,bytes);
    };
    std::array<std::byte,26> h{};read(0,h);
    if(h[0]!=std::byte{'8'}||h[1]!=std::byte{'B'}||h[2]!=std::byte{'P'}||h[3]!=std::byte{'S'}||
        integer(h,4,2,false)!=1||std::any_of(h.begin()+6,h.begin()+12,[](auto v){return v!=std::byte{};}))
        throw std::runtime_error("Only PSD version 1 composite is supported");
    const auto channels=static_cast<unsigned>(integer(h,12,2,false)),height=static_cast<unsigned>(integer(h,14,4,false)),
        width=static_cast<unsigned>(integer(h,18,4,false)),bits=static_cast<unsigned>(integer(h,22,2,false)),
        mode=static_cast<unsigned>(integer(h,24,2,false));
    if(!width||!height||width>30000||height>30000||width>limits.dimension||height>limits.dimension||
        multiply(width,height)>limits.total_pixels||(mode!=1&&mode!=3)||
        channels<(mode==3?3u:1u)||channels>8||(bits!=8&&bits!=16&&bits!=32))
        throw std::runtime_error("Unsupported PSD composite geometry or color model");
    std::uint64_t pos=26;
    // Skip length-delimited color-mode, resource and layer/mask sections.
    // This is composite reading, not validation or preservation of layers.
    for(unsigned section=0;section<3;++section){
        std::array<std::byte,4> size{};read(pos,size);pos+=4;
        const auto n=integer(size,0,4,false);
        if(n>length-pos)throw std::runtime_error("Invalid PSD section extent");
        if(section==0&&n)throw std::runtime_error("Unexpected RGB/gray PSD color-mode data");
        pos+=n;
    }
    std::array<std::byte,2> compression{};read(pos,compression);pos+=2;
    const auto codec=integer(compression,0,2,false);
    if(codec>1)throw std::runtime_error("PSD compression requires raw or PackBits");
    const auto row_bytes=static_cast<std::size_t>(width)*(bits/8);
    const auto output_row=row_bytes*channels;
    if(output_row>limits.chunk_bytes)throw std::runtime_error("PSD row exceeds transport budget");
    const auto rows=static_cast<std::size_t>(height)*channels;
    std::vector<std::uint64_t> offsets;
    std::vector<std::uint32_t> counts;
    if(codec==0){
        if(multiply(row_bytes,rows)!=length-pos)throw std::runtime_error("PSD raw composite extent mismatch");
    }else{
        std::vector<std::byte> table(rows*2);read(pos,table);pos+=table.size();
        offsets.resize(rows);counts.resize(rows);
        for(std::size_t i=0;i<rows;++i){
            const auto n=integer(table,i*2,2,false);
            if(!n||n>length-pos)throw std::runtime_error("Invalid PSD compressed row extent");
            offsets[i]=pos;counts[i]=static_cast<std::uint32_t>(n);pos+=n;
        }
        if(pos!=length)throw std::runtime_error("Trailing PSD composite bytes");
    }
    Page page{0,width,height,channels,bits,bits==32?3u:1u,mode==3?2u:1u,1,false,{},0};
    page.extra_count=channels-(mode==3?3u:1u); // unknown extra channel semantics, no alpha assumption
    const auto rows_per_block=static_cast<unsigned>(std::min<std::size_t>(height,limits.chunk_bytes/output_row));
    std::vector<std::byte> interleaved(static_cast<std::size_t>(rows_per_block)*output_row),row(row_bytes),encoded;
    for(unsigned y=0;y<height;){
        const auto take=std::min(rows_per_block,height-y);
        for(unsigned j=0;j<take;++j)for(unsigned c=0;c<channels;++c){
            const auto index=static_cast<std::size_t>(c)*height+y+j;
            if(!codec)read(pos+index*row_bytes,row);
            else{encoded.resize(counts[index]);read(offsets[index],encoded);packbits(encoded,row);}
            for(unsigned x=0;x<width;++x){
                const auto sample=static_cast<std::size_t>(x)*(bits/8);
                const auto dst=static_cast<std::size_t>(j)*output_row+
                    (static_cast<std::size_t>(x)*channels+c)*(bits/8);
                std::memcpy(interleaved.data()+dst,row.data()+sample,bits/8);
            }
        }
        sink(page,Region{0,y,width,take},std::span<const std::byte>(interleaved).first(take*output_row));
        y+=take;
    }
    return 1;
}
}
