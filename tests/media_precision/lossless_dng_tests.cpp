#include "professional_media/dng_blocks.hpp"
#include "image_processing/native_tiff_ipc.hpp"
#include <iostream>
#include <random>

namespace {
using Bytes=std::vector<std::byte>;
void require(bool v,const char* s){if(!v)throw std::runtime_error(s);}
void put(Bytes& b,unsigned v){b.push_back(static_cast<std::byte>(v&255u));}
void word(Bytes& b,unsigned v){put(b,v>>8);put(b,v);}
void mark(Bytes& b,unsigned m){put(b,255);put(b,m);}
void segment(Bytes& b,unsigned m,const Bytes& s){mark(b,m);word(b,static_cast<unsigned>(s.size()+2));b.insert(b.end(),s.begin(),s.end());}
struct Bits {
    Bytes& b;unsigned value{},used{};
    void add(unsigned v,unsigned n){
        for(unsigned i=n;i>0;--i){
            value=(value<<1)|((v>>(i-1))&1u);
            if(++used==8){put(b,value);if(value==255)put(b,0);used=value=0;}
        }
    }
    void flush(){if(used)add((1u<<(8-used))-1,8-used);}
};
int prediction(unsigned s,int a,int b,int c){
    const auto floor2=[](int n){return (n-(n<0&&n%2!=0?1:0))/2;};
    switch(s){
        case 1:return a;case 2:return b;case 3:return c;case 4:return a+b-c;
        case 5:return a+floor2(b-c);case 6:return b+floor2(a-c);case 7:return (a+b)/2;
        default:throw std::runtime_error("Fixture predictor");
    }
}
// Independent fixture encoder: fixed canonical 5-bit categories 0–16,
// full-swing modulo differences, unit sampling and optional row restarts.
Bytes encode(std::span<const std::uint16_t> values,unsigned w,unsigned h,unsigned c,
    unsigned precision,unsigned point,unsigned pred,unsigned restart_rows){
    Bytes b;mark(b,0xd8);
    Bytes table;put(table,0);for(unsigned i=1;i<=16;++i)put(table,i==5?17:0);
    for(unsigned i=0;i<=16;++i)put(table,i);
    segment(b,0xc4,table);
    Bytes frame;put(frame,precision);word(frame,h);word(frame,w);put(frame,c);
    for(unsigned i=0;i<c;++i){put(frame,i+1);put(frame,0x11);put(frame,0);}
    segment(b,0xc3,frame);
    if(restart_rows){Bytes s;word(s,restart_rows*w);segment(b,0xdd,s);}
    Bytes scan;put(scan,c);
    for(unsigned i=0;i<c;++i){put(scan,i+1);put(scan,0);}
    put(scan,pred);put(scan,0);put(scan,point);segment(b,0xda,scan);
    Bits bits{b};unsigned rst=0;
    const unsigned range=1u<<(precision-point);
    for(unsigned y=0;y<h;++y){
        const bool first=y==0||(restart_rows&&y%restart_rows==0);
        if(y&&first){bits.flush();mark(b,0xd0+rst);rst=(rst+1)%8;}
        for(unsigned x=0;x<w;++x)for(unsigned k=0;k<c;++k){
            const auto at=(static_cast<std::size_t>(y)*w+x)*c+k;
            const auto sample=[&](std::size_t i){return static_cast<int>(values[i]>>point);};
            int p=static_cast<int>(range/2);
            if(first){if(x)p=sample(at-c);}
            else if(!x)p=sample(at-static_cast<std::size_t>(w)*c);
            else p=prediction(pred,sample(at-c),sample(at-static_cast<std::size_t>(w)*c),
                sample(at-static_cast<std::size_t>(w)*c-c));
            int d=sample(at)-p;
            d=static_cast<int>((static_cast<unsigned>(d)+range/2)%range)-static_cast<int>(range/2);
            if(d==-32768){bits.add(16,5);continue;}
            unsigned category=0;for(auto n=static_cast<unsigned>(d<0?-d:d);n;n>>=1)++category;
            bits.add(category,5);
            if(category)bits.add(d<0?static_cast<unsigned>(d+static_cast<int>((1u<<category)-1)):
                static_cast<unsigned>(d),category);
        }
    }
    bits.flush();mark(b,0xd9);return b;
}
template<class F>void rejects(F&& f){
    bool failed=false;try{f();}catch(const std::runtime_error&){failed=true;}
    require(failed,"Malformed DNG or JPEG accepted");
}
void jpeg(){
    std::mt19937 rng(6291);
    for(unsigned pred=1;pred<=7;++pred)for(unsigned components=1;components<=4;++components)
        for(unsigned point:{0u,3u})for(unsigned restart:{0u,2u}){
            std::vector<std::uint16_t> samples(7u*5u*components);
            for(auto& v:samples)v=static_cast<std::uint16_t>((rng()&65535u)>>point<<point);
            samples[0]=0; // exercises the category 16 exception at full precision
            const auto b=encode(samples,7,5,components,16,point,pred,restart);
            const auto decoded=media::lossless_jpeg::decode(b,samples.size());
            require(decoded.samples==samples&&decoded.width==7&&decoded.height==5&&
                decoded.components==components&&decoded.precision==16,"Lossless JPEG sample mismatch");
            for(std::size_t i=0;i<b.size();++i)
                rejects([&]{static_cast<void>(media::lossless_jpeg::decode(std::span(b).first(i),samples.size()));});
        }
}
void dng(){
    // A two-strip DNG with a separate CFA IFD payload, independently encoded
    // as two SOF3 streams. The read callback records compressed block access.
    const std::vector<std::uint16_t> first{1,4000,2,3999,3,3998,4,3997};
    const std::vector<std::uint16_t> second{5,3996,6,3995};
    const auto j1=encode(first,4,2,1,12,0,1,0),j2=encode(second,4,1,1,12,0,4,0);
    struct Tag {unsigned key,type,count,value;};
    const unsigned tags_count=14,table=8+2+tags_count*12+4;
    const auto first_offset=table+16;
    const auto second_offset=first_offset+static_cast<unsigned>(j1.size());
    const std::array<Tag,14> tags{{{256,4,1,4},{257,4,1,3},{258,3,1,12},
        {259,3,1,7},{262,3,1,32803},{273,4,2,table},{277,3,1,1},{278,4,1,2},
        {279,4,2,table+8},{284,3,1,1},{33421,3,2,0x00020002u},{33422,1,4,0x02010100u},
        {50706,1,4,0x00000401u},{50707,1,4,0x00000101u}}};
    Bytes b;const auto le=[&](unsigned v,unsigned bytes){for(unsigned i=0;i<bytes;++i)put(b,v>>(8*i));};
    put(b,'I');put(b,'I');le(42,2);le(8,4);le(tags_count,2);
    for(const auto& t:tags){le(t.key,2);le(t.type,2);le(t.count,4);le(t.value,4);}
    le(0,4);le(first_offset,4);le(second_offset,4);le(static_cast<unsigned>(j1.size()),4);le(static_cast<unsigned>(j2.size()),4);
    b.insert(b.end(),j1.begin(),j1.end());b.insert(b.end(),j2.begin(),j2.end());
    unsigned accesses=0;std::vector<std::uint16_t> result;
    const auto read=[&](std::uint64_t at,std::span<std::byte> out){
        if(at==first_offset||at==second_offset)++accesses;
        require(at<=b.size()&&out.size()<=b.size()-at,"DNG read bounds");
        std::copy_n(b.begin()+static_cast<std::ptrdiff_t>(at),out.size(),out.begin());
    };
    const auto sink=[&](const media::native_tiff::Page& p,const media::native_tiff::Region& r,std::span<const std::byte> samples){
        require(p.width==4&&p.height==3&&p.bits==16&&r.width==4,"DNG geometry");
        for(std::size_t i=0;i<samples.size();i+=2)
            result.push_back(static_cast<std::uint16_t>(media::native_tiff::integer(samples,i,2,true)));
    };
    require(media::dng::decode(b.size(),read,sink)==1&&accesses==2,"DNG must decode each compressed strip separately");
    auto expected=first;expected.insert(expected.end(),second.begin(),second.end());
    require(result==expected,"DNG native sample mismatch");
    b.pop_back();rejects([&]{static_cast<void>(media::dng::decode(b.size(),read,sink));});
}
}
int main(){
    try{jpeg();dng();std::cout<<"112 SOF3 matrices, exhaustive truncations and independently read DNG strips passed\n";return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
