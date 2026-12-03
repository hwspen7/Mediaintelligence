#pragma once
#include "image_processing/native_tiff.hpp"
#include <bit>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace media::float_raster {
using native_tiff::Page;using native_tiff::Region;using native_tiff::Limits;
using native_tiff::multiply;
template<class Read>class Cursor{
    std::uint64_t length_,position_{},start_{};
    Read& read_;
    std::array<std::byte,65536> buffer_{};
    std::size_t size_{};
public:
    Cursor(std::uint64_t length,Read& read):length_(length),read_(read){}
    std::uint64_t position()const{return position_;}
    unsigned byte(){
        if(position_>=length_)throw std::runtime_error("Truncated floating raster");
        if(!size_||position_<start_||position_-start_>=size_){
            start_=position_;size_=static_cast<std::size_t>(std::min<std::uint64_t>(buffer_.size(),length_-position_));
            read_(start_,std::span(buffer_).first(size_));
        }
        return std::to_integer<unsigned>(buffer_[static_cast<std::size_t>(position_++-start_)]);
    }
    std::string line(){
        std::string s;
        while(s.size()<4096){
            const auto c=byte();
            if(c==10){if(!s.empty()&&s.back()=='\r')s.pop_back();return s;}
            if((c<32&&c!=9&&c!=13)||c>126)throw std::runtime_error("Non-ASCII floating raster header");
            s.push_back(static_cast<char>(c));
        }
        throw std::runtime_error("Floating raster header line exceeds policy");
    }
};
inline std::vector<std::string_view> words(std::string_view s){
    std::vector<std::string_view> out;
    while(!s.empty()){
        const auto first=s.find_first_not_of(" \t");
        if(first==std::string_view::npos)break;
        s.remove_prefix(first);
        const auto end=s.find_first_of(" \t");
        out.push_back(s.substr(0,end));
        if(end==std::string_view::npos)break;
        s.remove_prefix(end);
    }
    return out;
}
inline unsigned dimension(std::string_view v,Limits limits){
    unsigned n=0;
    const auto r=std::from_chars(v.data(),v.data()+v.size(),n);
    if(r.ec!=std::errc{}||r.ptr!=v.data()+v.size()||!n||n>limits.dimension)
        throw std::runtime_error("Invalid floating raster dimension");
    return n;
}
inline double number(std::string_view v){
    if(v.starts_with("+"))v.remove_prefix(1);
    if(v.empty())throw std::runtime_error("Missing floating raster number");
    double n=0;const auto r=std::from_chars(v.data(),v.data()+v.size(),n);
    if(r.ec!=std::errc{}||r.ptr!=v.data()+v.size()||!std::isfinite(n))
        throw std::runtime_error("Invalid floating raster number");
    return n;
}
inline void budget(std::uint64_t length,Limits limits){
    if(length<8||length>limits.source_bytes||!limits.chunk_bytes||limits.chunk_bytes>4u*1024u*1024u)
        throw std::runtime_error("Floating raster exceeds source policy");
}
template<class Read,class Sink>
std::uint32_t pfm(std::uint64_t length,Read&& read,Sink&& sink,Limits limits={}){
    static_assert(std::endian::native==std::endian::little);
    budget(length,limits);
    Cursor<std::remove_reference_t<Read>> cursor(length,read);
    const auto magic=cursor.line();
    if(magic!="PF"&&magic!="Pf")throw std::runtime_error("Invalid PFM signature");
    const auto next=[&]{
        for(unsigned i=0;i<64;++i){
            auto s=cursor.line();
            if(cursor.position()>65536)throw std::runtime_error("PFM header budget");
            const auto p=s.find_first_not_of(" \t");
            if(p==std::string::npos||s[p]=='#')continue;
            if(const auto comment=s.find('#');comment!=std::string::npos)s.resize(comment);
            return s;
        }
        throw std::runtime_error("Excessive PFM comments");
    };
    const auto dimensions=next();const auto d=words(dimensions);
    if(d.size()!=2)throw std::runtime_error("Invalid PFM geometry");
    const unsigned w=dimension(d[0],limits),h=dimension(d[1],limits),channels=magic=="PF"?3u:1u;
    const auto scale_line=next();const auto s=words(scale_line);
    if(s.size()!=1)throw std::runtime_error("Invalid PFM scale");
    const double signed_scale=number(s[0]),scale=std::abs(signed_scale);
    if(!scale||scale>1e30||scale<1e-30)throw std::runtime_error("PFM scale exceeds policy");
    const bool little=signed_scale<0;
    const auto start=cursor.position(),pixels=multiply(w,h),count=multiply(pixels,channels);
    if(pixels>limits.total_pixels||multiply(count,4)!=length-start)
        throw std::runtime_error("PFM binary sample extent mismatch");
    const auto input_row=static_cast<std::size_t>(w)*channels*4;
    const auto output_row=static_cast<std::size_t>(w)*channels*8;
    if(output_row>limits.chunk_bytes)throw std::runtime_error("PFM row exceeds transport policy");
    std::vector<std::byte> encoded(input_row);
    const auto rows=static_cast<unsigned>(std::min<std::size_t>(h,limits.chunk_bytes/output_row));
    std::vector<double> out(static_cast<std::size_t>(rows)*w*channels);
    // PFM rows are bottom-up. Emit top-down, with the signed header scale's
    // magnitude applied in binary64, retaining signed/negative/HDR samples.
    const Page page{0,w,h,channels,64,3,channels==3?2u:1u,1,true,{},0};
    for(unsigned y=0;y<h;){
        const auto take=std::min(rows,h-y);
        for(unsigned j=0;j<take;++j){
            read(start+static_cast<std::uint64_t>(h-1-y-j)*input_row,encoded);
            for(std::size_t i=0;i<input_row/4;++i){
                const auto raw=static_cast<std::uint32_t>(native_tiff::integer(encoded,i*4,4,little));
                out[static_cast<std::size_t>(j)*w*channels+i]=static_cast<double>(std::bit_cast<float>(raw))*scale;
            }
        }
        sink(page,Region{0,y,w,take},std::as_bytes(std::span<const double>(out).first(static_cast<std::size_t>(take)*w*channels)));
        y+=take;
    }
    return 1;
}
template<class C>std::array<unsigned,4> rgbe_pixel(C& c){
    return {c.byte(),c.byte(),c.byte(),c.byte()};
}
template<class C>void scanline(C& c,std::span<std::array<unsigned,4>> row){
    const auto width=row.size();
    auto first=rgbe_pixel(c);
    if(width>=8&&width<=32767&&first[0]==2&&first[1]==2&&!(first[2]&128u)){
        if((first[2]<<8|first[3])!=width)throw std::runtime_error("RGBE RLE row geometry");
        for(unsigned channel=0;channel<4;++channel){
            std::size_t x=0;
            while(x<width){
                const auto code=c.byte();
                if(!code)throw std::runtime_error("Zero RGBE RLE packet");
                const auto n=code>128?code-128:code;
                if(n>width-x)throw std::runtime_error("RGBE RLE packet overruns row");
                if(code>128){const auto v=c.byte();for(unsigned j=0;j<n;++j)row[x++][channel]=v;}
                else for(unsigned j=0;j<n;++j)row[x++][channel]=c.byte();
            }
        }
        return;
    }
    // Original RGBE stream: (1,1,1,count) repeats the preceding pixel.
    std::size_t x=0;unsigned shift=0;
    for(;;){
        if(first[0]==1&&first[1]==1&&first[2]==1){
            if(!x||shift>=32)throw std::runtime_error("Invalid old RGBE run");
            const auto n=static_cast<std::uint64_t>(first[3])<<shift;
            if(n>width-x)throw std::runtime_error("Old RGBE run overruns row");
            const auto previous=row[x-1];
            for(std::uint64_t j=0;j<n;++j)row[x++]=previous;
            shift+=8;
        }else{row[x++]=first;shift=0;}
        if(x==width)break;
        first=rgbe_pixel(c);
    }
}
inline unsigned orientation(std::string_view slow,std::string_view fast){
    if(slow=="-Y"&&fast=="+X")return 1;
    if(slow=="-Y"&&fast=="-X")return 2;
    if(slow=="+Y"&&fast=="-X")return 3;
    if(slow=="+Y"&&fast=="+X")return 4;
    if(slow=="+X"&&fast=="-Y")return 5;
    if(slow=="-X"&&fast=="-Y")return 6;
    if(slow=="-X"&&fast=="+Y")return 7;
    if(slow=="+X"&&fast=="+Y")return 8;
    throw std::runtime_error("Invalid RGBE axis order");
}
template<class Read,class Sink>
std::uint32_t rgbe(std::uint64_t length,Read&& read,Sink&& sink,Limits limits={}){
    static_assert(std::endian::native==std::endian::little);
    budget(length,limits);
    Cursor<std::remove_reference_t<Read>> cursor(length,read);
    const auto magic=cursor.line();
    if(magic!="#?RADIANCE"&&magic!="#?RGBE")throw std::runtime_error("Invalid RGBE signature");
    bool format=false,closed=false;
    for(unsigned i=0;i<256;++i){
        const auto line=cursor.line();
        if(cursor.position()>65536)throw std::runtime_error("RGBE header budget");
        if(line.empty()){closed=true;break;}
        if(line.starts_with("FORMAT=")){
            if(format||line!="FORMAT=32-bit_rle_rgbe")throw std::runtime_error("Unsupported RGBE format");
            format=true;
        }
        // Stored linear RGB is returned, not camera/display-calibrated RGB.
        // Exposure, color correction, primaries and other header fields are
        // not applied to or silently represented as calibrated output.
    }
    if(!format||!closed)throw std::runtime_error("Incomplete RGBE header");
    const auto resolution=cursor.line();const auto d=words(resolution);
    if(d.size()!=4)throw std::runtime_error("Invalid RGBE resolution");
    const auto orient=orientation(d[0],d[2]);
    const unsigned h=dimension(d[1],limits),w=dimension(d[3],limits);
    if(multiply(w,h)>limits.total_pixels||static_cast<std::uint64_t>(w)*3*8>limits.chunk_bytes)
        throw std::runtime_error("RGBE raster or row exceeds policy");
    const Page page{0,w,h,3,64,3,2,orient,true,{},0};
    std::vector<std::array<unsigned,4>> row(w);
    const auto rows=static_cast<unsigned>(std::min<std::size_t>(h,limits.chunk_bytes/(static_cast<std::size_t>(w)*24)));
    std::vector<double> out(static_cast<std::size_t>(rows)*w*3);
    for(unsigned y=0;y<h;){
        const auto take=std::min(rows,h-y);
        for(unsigned j=0;j<take;++j){
            scanline(cursor,row);
            for(unsigned x=0;x<w;++x){
                const auto& p=row[x];
                const auto factor=p[3]?std::ldexp(1.,static_cast<int>(p[3])-136):0.;
                for(unsigned c=0;c<3;++c)
                    out[(static_cast<std::size_t>(j)*w+x)*3+c]=p[3]?(static_cast<double>(p[c])+.5)*factor:0.;
            }
        }
        sink(page,Region{0,y,w,take},std::as_bytes(std::span<const double>(out).first(static_cast<std::size_t>(take)*w*3)));
        y+=take;
    }
    if(cursor.position()!=length)throw std::runtime_error("Trailing RGBE raster data");
    return 1;
}
}
