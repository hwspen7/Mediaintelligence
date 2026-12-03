#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace media::lossless_jpeg {
// Restricted ISO/IEC 10918-1 Annex H decoder for independent DNG strips/tiles:
// Huffman SOF3, one interleaved scan, unit sampling, row-aligned restarts.
// No external tables, arithmetic coding, DNL or legacy DNG 1.0 category 16.
inline constexpr std::size_t sample_limit=16u*1024u*1024u;
struct Image {unsigned width{},height{},components{},precision{};std::vector<std::uint16_t> samples;};
class Cursor {
    std::span<const std::byte> b_;
    std::size_t at_{};
public:
    explicit Cursor(std::span<const std::byte> b):b_(b){}
    unsigned byte(){
        if(at_==b_.size())throw std::runtime_error("Truncated lossless JPEG");
        return std::to_integer<unsigned>(b_[at_++]);
    }
    unsigned word(){const auto a=byte();return (a<<8)|byte();}
    unsigned marker(){
        if(byte()!=255)throw std::runtime_error("Missing lossless JPEG marker");
        auto m=byte();while(m==255)m=byte();
        if(!m)throw std::runtime_error("Unexpected stuffed JPEG marker");
        return m;
    }
    std::span<const std::byte> segment(){
        const auto n=word();
        if(n<2||n-2>b_.size()-at_)throw std::runtime_error("Invalid JPEG segment extent");
        const auto s=b_.subspan(at_,n-2);at_+=n-2;return s;
    }
    bool ended()const{return at_==b_.size();}
};
class Bits {
    Cursor& cursor_;
    unsigned value_{},remaining_{};
public:
    explicit Bits(Cursor& c):cursor_(c){}
    unsigned bit(){
        if(!remaining_){
            value_=cursor_.byte();
            if(value_==255&&cursor_.byte()!=0)throw std::runtime_error("Unexpected JPEG entropy marker");
            remaining_=8;
        }
        return (value_>>--remaining_)&1u;
    }
    unsigned take(unsigned n){
        unsigned v=0;for(unsigned i=0;i<n;++i)v=(v<<1)|bit();return v;
    }
    void marker(unsigned wanted){
        if(remaining_&&(value_&((1u<<remaining_)-1))!=((1u<<remaining_)-1))
            throw std::runtime_error("Invalid JPEG entropy padding");
        remaining_=0;
        if(cursor_.marker()!=wanted)throw std::runtime_error("Unexpected JPEG restart/end marker");
    }
};
struct Table {
    std::array<unsigned,17> first{},count{},offset{};
    std::vector<unsigned> symbols;
    bool valid{};
    void parse(Cursor& c){
        unsigned total=0,code=0;
        for(unsigned n=1;n<=16;++n){count[n]=c.byte();total+=count[n];}
        if(!total||total>256)throw std::runtime_error("Invalid lossless JPEG Huffman symbol count");
        unsigned at=0;
        for(unsigned n=1;n<=16;++n){
            first[n]=code;offset[n]=at;
            // JPEG reserves the all-ones code for entropy padding.
            if(count[n]&&code+count[n]>=(1u<<n))
                throw std::runtime_error("Oversubscribed or all-ones JPEG Huffman table");
            code=(code+count[n])<<1;at+=count[n];
        }
        symbols.clear();symbols.reserve(total);
        for(unsigned i=0;i<total;++i){
            const auto symbol=c.byte();
            if(symbol>16)throw std::runtime_error("Invalid lossless JPEG difference category");
            symbols.push_back(symbol);
        }
        valid=true;
    }
    unsigned symbol(Bits& b)const{
        if(!valid)throw std::runtime_error("Missing lossless JPEG Huffman table");
        unsigned code=0;
        for(unsigned n=1;n<=16;++n){
            code=(code<<1)|b.bit();
            if(code>=first[n]&&code-first[n]<count[n])return symbols[offset[n]+code-first[n]];
        }
        throw std::runtime_error("Invalid lossless JPEG Huffman code");
    }
};
inline int difference(Bits& bits,const Table& table,unsigned reduced_precision){
    const auto n=table.symbol(bits);
    if(n>reduced_precision)throw std::runtime_error("JPEG difference exceeds precision");
    if(!n)return 0;
    if(n==16)return -32768;
    const auto v=bits.take(n);
    return v<(1u<<(n-1))?static_cast<int>(v)-static_cast<int>((1u<<n)-1):static_cast<int>(v);
}
inline int half_floor(int v){return v>=0?v/2:-((-v+1)/2);}
inline int predictor(unsigned selection,int a,int b,int c){
    switch(selection){
        case 1:return a;case 2:return b;case 3:return c;case 4:return a+b-c;
        case 5:return a+half_floor(b-c);case 6:return b+half_floor(a-c);case 7:return (a+b)/2;
        default:throw std::runtime_error("Invalid lossless JPEG predictor");
    }
}
inline Image decode(std::span<const std::byte> source,std::size_t expected_samples){
    if(source.size()<16||source.size()>32u*1024u*1024u||!expected_samples||expected_samples>sample_limit)
        throw std::runtime_error("Lossless JPEG block exceeds policy");
    Cursor cursor(source);
    if(cursor.marker()!=0xd8)throw std::runtime_error("Missing lossless JPEG SOI");
    Image out;
    std::array<unsigned,4> ids{},scan_order{},table_ids{};
    std::array<Table,4> tables{};
    unsigned restart=0,selection=0,point=0;
    bool frame=false,scan=false,restart_seen=false;
    for(unsigned segments=0;segments<1024&&!scan;++segments){
        const auto marker=cursor.marker();
        if(marker==0xc3){
            if(frame)throw std::runtime_error("Duplicate lossless JPEG frame");
            Cursor s(cursor.segment());
            out.precision=s.byte();out.height=s.word();out.width=s.word();out.components=s.byte();
            if(out.precision<2||out.precision>16||!out.width||!out.height||
                !out.components||out.components>4||
                static_cast<std::uint64_t>(out.width)*out.height*out.components!=expected_samples)
                throw std::runtime_error("Lossless JPEG sample geometry mismatch");
            for(unsigned i=0;i<out.components;++i){
                ids[i]=s.byte();
                for(unsigned j=0;j<i;++j)if(ids[j]==ids[i])throw std::runtime_error("Duplicate JPEG component");
                if(s.byte()!=0x11||s.byte()!=0)throw std::runtime_error("Unsupported JPEG sampling or quantization");
            }
            if(!s.ended())throw std::runtime_error("Unexpected lossless JPEG frame fields");
            frame=true;
        }else if(marker==0xc4){
            Cursor s(cursor.segment());
            while(!s.ended()){
                const auto id=s.byte();
                if(id>=tables.size())throw std::runtime_error("Unsupported lossless JPEG Huffman table");
                tables[id].parse(s);
            }
        }else if(marker==0xdd){
            if(restart_seen)throw std::runtime_error("Duplicate JPEG restart interval");
            Cursor s(cursor.segment());restart=s.word();restart_seen=true;
            if(!s.ended())throw std::runtime_error("Invalid JPEG restart segment");
        }else if(marker==0xda){
            if(!frame)throw std::runtime_error("JPEG scan before frame");
            Cursor s(cursor.segment());
            if(s.byte()!=out.components)throw std::runtime_error("Only complete interleaved JPEG scan supported");
            std::array<bool,4> seen{};
            for(unsigned i=0;i<out.components;++i){
                const auto id=s.byte(),table=s.byte();
                unsigned component=0;
                while(component<out.components&&ids[component]!=id)++component;
                if(component==out.components||seen[component]||(table&15u)||(table>>4)>=tables.size()||
                    !tables[table>>4].valid)
                    throw std::runtime_error("Invalid lossless JPEG scan component");
                seen[component]=true;scan_order[i]=component;table_ids[i]=table>>4;
            }
            selection=s.byte();
            if(s.byte()!=0)throw std::runtime_error("Invalid lossless JPEG spectral field");
            point=s.byte();
            if(!s.ended()||selection<1||selection>7||point>=out.precision||
                (restart&&restart%out.width))
                throw std::runtime_error("Unsupported lossless JPEG prediction or restart geometry");
            scan=true;
        }else if((marker>=0xe0&&marker<=0xef)||marker==0xfe){
            static_cast<void>(cursor.segment());
        }else throw std::runtime_error("Unsupported lossless JPEG marker");
    }
    if(!frame||!scan)throw std::runtime_error("Incomplete lossless JPEG headers");
    const unsigned reduced=out.precision-point,mask=(1u<<reduced)-1u,initial=1u<<(reduced-1);
    const auto restart_rows=restart?restart/out.width:out.height;
    out.samples.resize(expected_samples);
    Bits bits(cursor);
    unsigned restart_index=0;
    for(unsigned y=0;y<out.height;++y){
        const bool first=y%restart_rows==0;
        if(y&&first&&restart){bits.marker(0xd0u+restart_index);restart_index=(restart_index+1)%8;}
        for(unsigned x=0;x<out.width;++x){
            const auto base=(static_cast<std::size_t>(y)*out.width+x)*out.components;
            for(unsigned i=0;i<out.components;++i){
                const auto c=scan_order[i];const auto at=base+c;
                int predicted=static_cast<int>(initial);
                if(first){
                    if(x)predicted=out.samples[at-out.components];
                }else{
                    const auto above=at-static_cast<std::size_t>(out.width)*out.components;
                    if(!x)predicted=out.samples[above];
                    else predicted=predictor(selection,out.samples[at-out.components],out.samples[above],
                        out.samples[above-out.components]);
                }
                const auto delta=difference(bits,tables[table_ids[i]],reduced);
                out.samples[at]=static_cast<std::uint16_t>(static_cast<unsigned>(predicted+delta)&mask);
            }
        }
    }
    bits.marker(0xd9);
    if(!cursor.ended())throw std::runtime_error("Trailing lossless JPEG data");
    if(point)for(auto& v:out.samples)v=static_cast<std::uint16_t>(static_cast<unsigned>(v)<<point);
    return out;
}
}
