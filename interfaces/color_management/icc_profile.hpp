#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace media::color {
struct IccProfile {
    unsigned major{}, tags{};
    std::array<char,4> device_class{}, color_space{}, connection_space{};
};
inline std::uint32_t icc_u32(std::span<const std::byte> b,std::size_t at){
    if(at>b.size()||b.size()-at<4)throw std::runtime_error("Truncated ICC field");
    std::uint32_t value=0;
    for(unsigned i=0;i<4;++i)value=(value<<8)|std::to_integer<std::uint32_t>(b[at+i]);
    return value;
}
inline std::array<char,4> icc_signature(std::span<const std::byte> b,std::size_t at){
    if(at>b.size()||b.size()-at<4)throw std::runtime_error("Truncated ICC signature");
    std::array<char,4> s{};
    for(unsigned i=0;i<4;++i)s[i]=static_cast<char>(std::to_integer<unsigned char>(b[at+i]));
    return s;
}
inline bool signature_is(const std::array<char,4>& s,std::string_view v){
    return std::string_view(s.data(),s.size())==v;
}
// Validate the profile envelope and tag table before passing opaque payloads
// to the OS color-management engine. Payload semantics remain its responsibility.
inline IccProfile validate_icc(std::span<const std::byte> b){
    if(b.size()<132||b.size()>4u*1024u*1024u||icc_u32(b,0)!=b.size()||
        !signature_is(icc_signature(b,36),"acsp"))
        throw std::runtime_error("ICC header or extent invalid");
    const auto version=std::to_integer<unsigned>(b[8]);
    const auto device=icc_signature(b,12),space=icc_signature(b,16),pcs=icc_signature(b,20);
    if((version!=2&&version!=4)||(!signature_is(pcs,"XYZ ")&&!signature_is(pcs,"Lab "))||
        (!signature_is(device,"scnr")&&!signature_is(device,"mntr")&&!signature_is(device,"prtr")&&
            !signature_is(device,"spac")))
        throw std::runtime_error("Unsupported ICC profile class, version or PCS");
    const auto count=icc_u32(b,128);
    if(!count||count>4096||count>(b.size()-132)/12)
        throw std::runtime_error("ICC tag table exceeds policy");
    const auto table_end=132u+static_cast<std::size_t>(count)*12;
    std::set<std::uint32_t> names;
    std::vector<std::pair<std::size_t,std::size_t>> ranges;
    ranges.reserve(count);
    for(std::uint32_t i=0;i<count;++i){
        const auto at=132u+static_cast<std::size_t>(i)*12;
        const auto name=icc_u32(b,at),offset=icc_u32(b,at+4),size=icc_u32(b,at+8);
        if(!name||!names.insert(name).second||offset%4||offset<table_end||
            offset>b.size()||size<8||size>b.size()-offset)
            throw std::runtime_error("Invalid ICC tag extent or name");
        if(icc_u32(b,offset+4)!=0)throw std::runtime_error("ICC tag reserved field is not zero");
        ranges.emplace_back(offset,static_cast<std::size_t>(offset)+size);
    }
    std::sort(ranges.begin(),ranges.end());
    for(std::size_t i=1;i<ranges.size();++i)
        if(ranges[i].first<ranges[i-1].second&&ranges[i]!=ranges[i-1])
            throw std::runtime_error("Partially overlapping ICC payloads");
    return {version,count,device,space,pcs};
}
struct OrientedGeometry {std::uint32_t width{},height{};};
inline OrientedGeometry oriented_geometry(std::uint32_t w,std::uint32_t h,unsigned orientation){
    if(!w||!h||orientation<1||orientation>8)throw std::invalid_argument("Invalid EXIF orientation");
    return orientation>=5?OrientedGeometry{h,w}:OrientedGeometry{w,h};
}
inline std::array<std::uint32_t,2> source_coordinate(std::uint32_t x,std::uint32_t y,
    std::uint32_t w,std::uint32_t h,unsigned orientation){
    const auto size=oriented_geometry(w,h,orientation);
    if(x>=size.width||y>=size.height)throw std::invalid_argument("Oriented coordinate out of bounds");
    switch(orientation){
        case 1:return {x,y};
        case 2:return {w-1-x,y};
        case 3:return {w-1-x,h-1-y};
        case 4:return {x,h-1-y};
        case 5:return {y,x};
        case 6:return {y,h-1-x};
        case 7:return {w-1-y,h-1-x};
        case 8:return {w-1-y,x};
        default:throw std::invalid_argument("Invalid EXIF orientation");
    }
}
}
