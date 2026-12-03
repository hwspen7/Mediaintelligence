#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <vector>

namespace media::native_tiff {
struct Limits {
    std::uint64_t source_bytes{16ull*1024*1024*1024};
    std::uint64_t total_pixels{2ull*1024*1024*1024};
    std::uint32_t dimension{262144},pages{4096},blocks{1048576};
    std::size_t chunk_bytes{4u*1024u*1024u};
};
// Explicit review transport provenance. Zero means native/unmanaged codes.
enum class ColorDomain : std::uint32_t { native=0,icc_srgb=1,nclx_sdr=2,nclx_pq=3,nclx_hlg=4,exif_srgb=5,assumed_srgb=6 };
struct Page {
    std::uint32_t index{},width{},height{},channels{},bits{},sample_format{},photometric{},orientation{};
    bool little_endian{};
    // 0 unspecified, 1 associated alpha, 2 unassociated alpha. Other extra
    // channels are retained verbatim; they are not interpreted as color.
    std::array<std::uint16_t,8> extra{};
    std::uint32_t extra_count{};
    ColorDomain color_domain{};
};
struct Region {std::uint32_t x{},y{},width{},height{};};
inline std::uint64_t multiply(std::uint64_t a,std::uint64_t b){
    if(b&&a>std::numeric_limits<std::uint64_t>::max()/b)
        throw std::runtime_error("TIFF arithmetic overflow");
    return a*b;
}
inline std::uint64_t integer(std::span<const std::byte> bytes,std::size_t at,unsigned n,bool little){
    if(!n||n>8||at>bytes.size()||n>bytes.size()-at)
        throw std::runtime_error("Truncated TIFF field");
    std::uint64_t out=0;
    for(unsigned i=0;i<n;++i){
        const auto offset=little?i:n-1-i;
        out|=std::to_integer<std::uint64_t>(bytes[at+offset])<<(8*i);
    }
    return out;
}
inline unsigned type_size(unsigned type){
    switch(type){
        case 1:case 2:case 6:case 7:return 1;
        case 3:case 8:return 2;
        case 4:case 9:case 11:case 13:return 4;
        case 5:case 10:case 12:case 16:case 17:case 18:return 8;
        default:throw std::runtime_error("Unsupported TIFF tag type");
    }
}
template<class Read,class Sink>
std::uint32_t decode(std::uint64_t length,Read&& input,Sink&& sink,Limits limits={}){
    if(length<8||length>limits.source_bytes||!limits.chunk_bytes||
        limits.chunk_bytes>32u*1024u*1024u||!limits.blocks||!limits.pages)
        throw std::runtime_error("TIFF source or limits outside policy");
    const auto read=[&](std::uint64_t offset,std::span<std::byte> out){
        if(offset>length||out.size()>length-offset)
            throw std::runtime_error("TIFF read outside source");
        input(offset,out);
    };
    std::array<std::byte,16> header{};
    read(0,std::span(header).first(8));
    const bool little=header[0]==std::byte{'I'}&&header[1]==std::byte{'I'};
    if(!little&&!(header[0]==std::byte{'M'}&&header[1]==std::byte{'M'}))
        throw std::runtime_error("Invalid TIFF endian marker");
    const auto get=[&](std::span<const std::byte> b,std::size_t at,unsigned n){
        return integer(b,at,n,little);
    };
    const auto magic=get(header,2,2);
    const bool big=magic==43;
    if(!big&&magic!=42)throw std::runtime_error("Invalid TIFF magic");
    if(big){
        read(8,std::span(header).subspan(8,8));
        if(get(header,4,2)!=8||get(header,6,2))
            throw std::runtime_error("Unsupported BigTIFF offset size");
    }
    const unsigned pointer_bytes=big?8u:4u,count_bytes=big?8u:2u,entry_bytes=big?20u:12u;
    std::uint64_t ifd=get(header,big?8u:4u,pointer_bytes),work=0;
    const auto minimum=big?16u:8u;
    std::set<std::uint64_t> visited;
    std::uint32_t page_index=0;
    while(ifd){
        if(ifd<minimum||ifd%2||!visited.insert(ifd).second||page_index>=limits.pages)
            throw std::runtime_error("Invalid or cyclic TIFF directory");
        std::array<std::byte,8> count_buffer{};
        read(ifd,std::span(count_buffer).first(count_bytes));
        const auto count=get(count_buffer,0,count_bytes);
        if(!count||count>4096||length-ifd<count_bytes||
            multiply(count,entry_bytes)+pointer_bytes>length-ifd-count_bytes)
            throw std::runtime_error("TIFF directory exceeds policy");
        std::vector<std::byte> entries(static_cast<std::size_t>(count*entry_bytes+pointer_bytes));
        read(ifd+count_bytes,entries);
        struct Entry {unsigned type{};std::uint64_t count{},offset{};std::array<std::byte,8> inline_data{};};
        std::map<unsigned,Entry> tags;
        for(std::uint64_t i=0;i<count;++i){
            const auto at=static_cast<std::size_t>(i*entry_bytes);
            const auto tag=static_cast<unsigned>(get(entries,at,2));
            Entry e;
            e.type=static_cast<unsigned>(get(entries,at+2,2));
            e.count=get(entries,at+4,big?8u:4u);
            const auto value_at=at+(big?12u:8u);
            e.offset=get(entries,value_at,pointer_bytes);
            std::copy_n(entries.begin()+static_cast<std::ptrdiff_t>(value_at),pointer_bytes,e.inline_data.begin());
            if(!tag||!e.count||!tags.emplace(tag,e).second)
                throw std::runtime_error("Duplicate or empty TIFF tag");
        }
        const auto next=get(entries,static_cast<std::size_t>(count*entry_bytes),pointer_bytes);
        const auto values=[&](unsigned tag,std::uint64_t limit){
            const auto it=tags.find(tag);
            if(it==tags.end())return std::vector<std::uint64_t>{};
            const auto& e=it->second;
            if(e.type!=1&&e.type!=3&&e.type!=4&&e.type!=16)
                throw std::runtime_error("Invalid TIFF integer tag type");
            if(!big&&e.type==16)throw std::runtime_error("LONG8 in classic TIFF");
            const auto size=type_size(e.type);
            const auto bytes=multiply(size,e.count);
            if(e.count>limit||bytes>8ull*limits.blocks)
                throw std::runtime_error("TIFF tag array exceeds policy");
            std::vector<std::byte> raw(static_cast<std::size_t>(bytes));
            if(bytes<=pointer_bytes)std::copy_n(e.inline_data.begin(),raw.size(),raw.begin());
            else {if(e.offset<minimum)throw std::runtime_error("Invalid TIFF external tag offset");read(e.offset,raw);}
            std::vector<std::uint64_t> out;
            out.reserve(static_cast<std::size_t>(e.count));
            for(std::uint64_t i=0;i<e.count;++i)out.push_back(get(raw,static_cast<std::size_t>(i*size),size));
            return out;
        };
        const auto scalar=[&](unsigned tag,std::uint64_t fallback){
            const auto v=values(tag,1);return v.empty()?fallback:v.front();
        };
        const auto w=scalar(256,0),h=scalar(257,0),channels=scalar(277,1);
        if(!w||!h||w>limits.dimension||h>limits.dimension||!channels||channels>8)
            throw std::runtime_error("TIFF page geometry exceeds policy");
        const auto n=multiply(w,h);
        if(work>limits.total_pixels||n>limits.total_pixels-work)
            throw std::runtime_error("TIFF total pixel budget exceeded");
        work+=n;
        const auto compression=scalar(259,1),photo=scalar(262,0),orientation=scalar(274,1);
        if(compression!=1||scalar(284,1)!=1||scalar(317,1)!=1||scalar(266,1)!=1||
            (photo!=0&&photo!=1&&photo!=2)||!orientation||orientation>8||
            (photo==2&&channels<3))
            throw std::runtime_error("Unsupported native TIFF layout or compression");
        const auto uniform=[&](unsigned tag,std::uint64_t fallback){
            const auto v=values(tag,8);
            if(v.empty())return fallback;
            if(v.size()!=channels||!std::all_of(v.begin(),v.end(),[&](auto x){return x==v.front();}))
                throw std::runtime_error("Unsupported mixed TIFF sample representation");
            return v.front();
        };
        const auto bits=uniform(258,1),format=uniform(339,1);
        if((format==1||format==2)?(bits!=8&&bits!=16&&bits!=32):
            (format!=3||(bits!=16&&bits!=32&&bits!=64)))
            throw std::runtime_error("Unsupported native TIFF sample representation");
        Page page{page_index,static_cast<std::uint32_t>(w),static_cast<std::uint32_t>(h),
            static_cast<std::uint32_t>(channels),static_cast<std::uint32_t>(bits),
            static_cast<std::uint32_t>(format),static_cast<std::uint32_t>(photo),
            static_cast<std::uint32_t>(orientation),little,{},0};
        const auto extra=values(338,8);
        const auto color_channels=photo==2?3u:1u;
        if(extra.size()>channels-color_channels)
            throw std::runtime_error("Invalid TIFF extra sample count");
        page.extra_count=static_cast<std::uint32_t>(extra.size());
        for(std::size_t i=0;i<extra.size();++i){
            if(extra[i]>2)throw std::runtime_error("Invalid TIFF extra sample type");
            page.extra[i]=static_cast<std::uint16_t>(extra[i]);
        }
        const auto sample_bytes=channels*(bits/8);
        const bool tiled=tags.contains(324)||tags.contains(325)||tags.contains(322)||tags.contains(323);
        if(tiled&&(tags.contains(273)||tags.contains(279)))throw std::runtime_error("Ambiguous TIFF strip and tile layout");
        const auto bw=tiled?scalar(322,0):w;
        const auto bh=tiled?scalar(323,0):std::min(h,scalar(278,h));
        if(!bw||!bh||bw>limits.dimension||bh>limits.dimension)
            throw std::runtime_error("Invalid TIFF block geometry");
        const auto across=(w+bw-1)/bw,down=(h+bh-1)/bh,block_count=multiply(across,down);
        if(block_count>limits.blocks)throw std::runtime_error("TIFF block count exceeds policy");
        const auto offsets=values(tiled?324:273,block_count);
        const auto byte_counts=values(tiled?325:279,block_count);
        if(offsets.size()!=block_count||byte_counts.size()!=block_count)
            throw std::runtime_error("Missing TIFF block offset or byte count");
        std::vector<std::pair<std::uint64_t,std::uint64_t>> extents;
        extents.reserve(offsets.size());
        for(std::uint64_t block=0;block<block_count;++block){
            const auto y=(block/across)*bh;
            const auto stored_h=tiled?bh:std::min(bh,h-y);
            const auto expected=multiply(multiply(bw,stored_h),sample_bytes);
            const auto i=static_cast<std::size_t>(block);
            if(offsets[i]<minimum||offsets[i]>length||byte_counts[i]!=expected||expected>length-offsets[i])
                throw std::runtime_error("TIFF block extent mismatch");
            extents.emplace_back(offsets[i],offsets[i]+expected);
        }
        std::sort(extents.begin(),extents.end());
        for(std::size_t i=1;i<extents.size();++i)
            if(extents[i].first<extents[i-1].second)
                throw std::runtime_error("Overlapping TIFF pixel blocks");
        for(std::uint64_t block=0;block<block_count;++block){
            const auto x=(block%across)*bw,y=(block/across)*bh;
            const auto visible_w=std::min(bw,w-x),visible_h=std::min(bh,h-y);
            const auto row_bytes=multiply(visible_w,sample_bytes),stride=multiply(bw,sample_bytes);
            if(row_bytes>limits.chunk_bytes)throw std::runtime_error("TIFF row exceeds chunk budget");
            const auto rows=std::min<std::uint64_t>(visible_h,limits.chunk_bytes/row_bytes);
            std::vector<std::byte> buffer(static_cast<std::size_t>(rows*row_bytes));
            for(std::uint64_t row=0;row<visible_h;){
                const auto take=std::min(rows,visible_h-row);
                auto out=std::span(buffer).first(static_cast<std::size_t>(take*row_bytes));
                const auto start=offsets[static_cast<std::size_t>(block)]+row*stride;
                if(row_bytes==stride)read(start,out);
                else for(std::uint64_t j=0;j<take;++j)
                    read(start+j*stride,out.subspan(static_cast<std::size_t>(j*row_bytes),static_cast<std::size_t>(row_bytes)));
                sink(page,Region{static_cast<std::uint32_t>(x),static_cast<std::uint32_t>(y+row),
                    static_cast<std::uint32_t>(visible_w),static_cast<std::uint32_t>(take)},
                    std::span<const std::byte>(out));
                row+=take;
            }
        }
        ++page_index;ifd=next;
    }
    if(!page_index)throw std::runtime_error("Missing TIFF image directory");
    return page_index;
}
} // namespace media::native_tiff
