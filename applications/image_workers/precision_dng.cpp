#include "precision_dng.hpp"
#include <map>
#include <string_view>
#include <vector>
namespace media_worker {
std::optional<media::PrecisionImage> decode_simple_dng(std::span<const std::byte> input,unsigned index){
    if(input.size()<8)return {};
    const std::string_view sig(reinterpret_cast<const char*>(input.data()),4);
    const bool little=sig==std::string_view("II\x2a\0",4);
    if(!little&&sig!=std::string_view("MM\0\x2a",4))return {};
    const auto read=[&](std::size_t offset,unsigned bytes){
        if(offset>input.size()||bytes>input.size()-offset)throw std::invalid_argument("Truncated DNG field");
        std::uint32_t value{};
        for(unsigned n=0;n<bytes;++n)value=(value<<8)|std::to_integer<unsigned>(input[offset+(little?bytes-1-n:n)]);
        return value;
    };
    const auto directory=static_cast<std::size_t>(read(4,4));if(directory<8)return {};
    const auto count=read(directory,2);
    if(count>4096)throw std::invalid_argument("DNG directory budget exceeded");
    struct Tag{unsigned type,count;std::size_t position;};
    std::map<unsigned,Tag> tags;
    for(std::size_t n=0;n<count;++n){
        const auto at=directory+2+n*12;
        const auto id=read(at,2);
        if(!tags.emplace(id,Tag{read(at+2,2),read(at+4,4),at+8}).second)throw std::invalid_argument("Duplicate DNG tag");
    }
    const auto next=directory+2+static_cast<std::size_t>(count)*12;
    if(!tags.contains(50706)||tags.contains(330)||read(next,4)!=0)return {};
    const auto get=[&](unsigned id,std::uint32_t fallback){
        const auto it=tags.find(id);if(it==tags.end())return fallback;
        const auto tag=it->second;
        if(tag.count!=1||(tag.type!=3&&tag.type!=4))throw std::invalid_argument("Unsupported scalar DNG tag");
        return read(tag.position,tag.type==3?2u:4u);
    };
    if(get(262,0)!=32803||get(259,1)!=1||get(277,1)!=1||get(284,1)!=1||get(339,1)!=1||
       get(266,1)!=1||get(317,1)!=1||get(254,0)!=0)return {};
    // Scalar black/white only; patterns, rational levels and linearization
    // remain in the general LibRaw path rather than losing metadata.
    for(unsigned id:{50714u,50717u}){
        const auto it=tags.find(id);
        if(it!=tags.end()&&(it->second.count!=1||(it->second.type!=3&&it->second.type!=4)))return {};
    }
    if(tags.contains(50712)||tags.contains(50715)||tags.contains(50716)||tags.contains(50713))return {};
    // Require explicit CFA pattern metadata before calling this raw evidence.
    if(!tags.contains(33421)||!tags.contains(33422))return {};
    const auto bits=get(258,0);
    if(bits!=8&&bits!=10&&bits!=12&&bits!=14&&bits!=16)return {};
    if(index)throw std::invalid_argument("DNG frame index unavailable");
    const auto w=get(256,0),h=get(257,0);
    const auto pixels=static_cast<std::uint64_t>(w)*h;
    if(!pixels||pixels>media::precision_pixel_limit||w>65536||h>65536)throw std::runtime_error("DNG geometry exceeds budget");
    const bool tiled=tags.contains(324)||tags.contains(325);
    const auto tw=tiled?get(322,0):w,th=tiled?get(323,0):std::min(h,get(278,h));
    if(!tw||!th||tw>65536||th>65536)throw std::invalid_argument("Invalid DNG block geometry");
    const auto nx=(w+tw-1)/tw,ny=(h+th-1)/th;
    const auto blocks=static_cast<std::uint64_t>(nx)*ny;
    if(!blocks||blocks>1048576)throw std::invalid_argument("DNG block count exceeds policy");
    const auto table=[&](unsigned id,std::uint64_t n){
        const auto it=tags.find(id);
        if(it==tags.end()||it->second.count!=blocks||(it->second.type!=3&&it->second.type!=4))throw std::invalid_argument("Invalid DNG block table");
        const auto tag=it->second;const unsigned size=tag.type==3?2u:4u;
        const auto offset=blocks*size<=4?tag.position:static_cast<std::size_t>(read(tag.position,4));
        if(offset>input.size()||blocks*size>input.size()-offset)throw std::invalid_argument("Truncated DNG block table");
        return read(offset+static_cast<std::size_t>(n)*size,size);
    };
    media::SampleAccumulator stats;
    std::vector<std::pair<std::uint64_t,std::uint64_t>> ranges;ranges.reserve(static_cast<std::size_t>(blocks));
    for(unsigned by=0;by<ny;++by)for(unsigned bx=0;bx<nx;++bx){
        const auto n=static_cast<std::uint64_t>(by)*nx+bx;
        const auto offset=table(tiled?324u:273u,n),length=table(tiled?325u:279u,n);
        const auto visible_w=std::min(tw,w-bx*tw),visible_h=std::min(th,h-by*th);
        const auto stored_h=tiled?th:visible_h;
        const auto row_bytes=(static_cast<std::uint64_t>(tw)*bits+7)/8;
        const auto expected=row_bytes*stored_h;
        if(offset<next+4||expected!=length||offset>input.size()||length>input.size()-offset)
            throw std::invalid_argument("Invalid uncompressed DNG block extent");
        ranges.emplace_back(offset,static_cast<std::uint64_t>(offset)+length);
        for(unsigned y=0;y<visible_h;++y)for(unsigned x=0;x<visible_w;++x){
            const auto row=static_cast<std::size_t>(offset+static_cast<std::uint64_t>(y)*row_bytes);
            if(bits==8||bits==16)stats.append(read(row+static_cast<std::size_t>(x)*(bits/8),bits/8));
            else{
                // TIFF FillOrder=1 packed samples, most significant bit first.
                const auto bit=static_cast<std::uint64_t>(x)*bits;
                std::uint32_t value{};
                for(unsigned k=0;k<bits;++k){
                    const auto position=bit+k;
                    const auto byte=std::to_integer<unsigned>(input[row+static_cast<std::size_t>(position/8)]);
                    value=(value<<1)|((byte>>(7u-static_cast<unsigned>(position%8)))&1u);
                }
                stats.append(value);
            }
        }
    }
    std::sort(ranges.begin(),ranges.end());
    for(std::size_t n=1;n<ranges.size();++n)
        if(ranges[n].first<ranges[n-1].second)throw std::invalid_argument("Overlapping DNG data blocks");
    // Preserve existing raw orientation convention (LibRaw flip code).
    constexpr std::array<unsigned,9> flips{0,0,1,3,2,4,6,7,5};
    const auto orientation=get(274,1);if(!orientation||orientation>8)throw std::invalid_argument("Invalid DNG orientation");
    media::PrecisionImage result{w,h,1,bits,0,1,media::PixelDomain::raw_unsigned_sensor,
        get(50714,0),get(50717,(1u<<bits)-1),flips[orientation],{}};
    result.channel[0]=stats.finish();media::validate_precision(result);return result;
}
}
