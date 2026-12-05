#pragma once
#include "image_processing/native_tiff.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include "system_security/worker_containment.hpp"
#include <functional>

namespace media::native_tiff {
inline constexpr std::uint32_t request_kind=8,response_kind=9,version=11;
inline constexpr std::size_t request_bytes=24,block_header=84,footer_bytes=16;
inline constexpr std::size_t max_chunk_bytes=4u*1024u*1024u;
inline constexpr std::uint32_t max_chunks=1048576;
// Shared request contract for both the host and isolated decoder.
inline constexpr std::uint32_t scaled_webp_codec=22,scaled_wic_codec=23;
inline constexpr std::uint32_t max_codec=scaled_wic_codec;
[[nodiscard]] inline constexpr bool valid_codec(std::uint32_t codec) noexcept{
    return codec<=max_codec;
}
[[nodiscard]] inline bool valid_request(std::span<const std::byte> request){
    return request.size()==request_bytes&&wire_read(request,0)==version&&
        valid_codec(wire_read(request,20));
}
struct BlockView {Page page;Region region;std::span<const std::byte> samples;};
inline BlockView read_block(std::span<const std::byte> raw){
    if(raw.size()<block_header||wire_read(raw,0)!=version||wire_read(raw,4)!=1)
        throw std::runtime_error("Unknown typed TIFF block protocol");
    Page p{wire_read(raw,8),wire_read(raw,12),wire_read(raw,16),wire_read(raw,20),
        wire_read(raw,24),wire_read(raw,28),wire_read(raw,32),wire_read(raw,36),
        wire_read(raw,40)==1,{},wire_read(raw,44),static_cast<ColorDomain>(wire_read(raw,80))};
    const Region r{wire_read(raw,64),wire_read(raw,68),wire_read(raw,72),wire_read(raw,76)};
    if(static_cast<unsigned>(p.color_domain)>6||
        (p.color_domain!=ColorDomain::native&&(p.channels!=4||p.bits!=64||p.sample_format!=3||p.photometric!=2||p.extra_count!=1||p.orientation!=1))||
        wire_read(raw,40)>1||p.index>=Limits{}.pages||!p.width||!p.height||
        p.width>Limits{}.dimension||p.height>Limits{}.dimension||!p.channels||p.channels>8||
        ((p.sample_format==1||p.sample_format==2)?(p.bits!=8&&p.bits!=16&&p.bits!=32):
          (p.sample_format!=3||(p.bits!=16&&p.bits!=32&&p.bits!=64)))||
        (p.photometric!=0&&p.photometric!=1&&p.photometric!=2)||
        (p.photometric==2&&p.channels<3)||!p.orientation||p.orientation>8||
        p.extra_count>p.channels-(p.photometric==2?3u:1u)||
        !r.width||!r.height||r.x>=p.width||r.y>=p.height||r.width>p.width-r.x||r.height>p.height-r.y)
        throw std::runtime_error("Invalid typed TIFF block geometry or sample type");
    for(unsigned i=0;i<8;++i){
        const auto word=wire_read(raw,48+(i/2)*4);
        const auto value=(word>>(16*(i%2)))&65535u;
        if(value>2||(i>=p.extra_count&&value))throw std::runtime_error("Invalid TIFF extra sample metadata");
        p.extra[i]=static_cast<std::uint16_t>(value);
    }
    if(p.color_domain!=ColorDomain::native&&p.extra[0]!=2)throw std::runtime_error("Managed transport requires straight alpha");
    const auto bytes=multiply(multiply(r.width,r.height),p.channels*(p.bits/8));
    if(bytes>max_chunk_bytes||bytes!=raw.size()-block_header)
        throw std::runtime_error("Typed TIFF block extent mismatch");
    return {p,r,raw.subspan(block_header)};
}
inline std::size_t write_block(std::span<std::byte> target,const Page& p,const Region& r,
    std::span<const std::byte> samples){
    if(target.size()<block_header||samples.size()>target.size()-block_header)
        throw std::runtime_error("Typed TIFF output exceeds mapping");
    const std::array<std::uint32_t,21> fields{version,1,p.index,p.width,p.height,p.channels,p.bits,
        p.sample_format,p.photometric,p.orientation,p.little_endian?1u:0u,p.extra_count,
        static_cast<std::uint32_t>(p.extra[0])|(static_cast<std::uint32_t>(p.extra[1])<<16),
        static_cast<std::uint32_t>(p.extra[2])|(static_cast<std::uint32_t>(p.extra[3])<<16),
        static_cast<std::uint32_t>(p.extra[4])|(static_cast<std::uint32_t>(p.extra[5])<<16),
        static_cast<std::uint32_t>(p.extra[6])|(static_cast<std::uint32_t>(p.extra[7])<<16),
        r.x,r.y,r.width,r.height,static_cast<std::uint32_t>(p.color_domain)};
    for(std::size_t i=0;i<fields.size();++i)wire_write(target,i*4,fields[i]);
    std::copy(samples.begin(),samples.end(),target.begin()+block_header);
    const auto bytes=block_header+samples.size();
    static_cast<void>(read_block(target.first(bytes)));
    return bytes;
}
inline bool same_page(const Page& a,const Page& b){
    return a.index==b.index&&a.width==b.width&&a.height==b.height&&a.channels==b.channels&&
        a.bits==b.bits&&a.sample_format==b.sample_format&&a.photometric==b.photometric&&
        a.orientation==b.orientation&&a.little_endian==b.little_endian&&
        a.extra_count==b.extra_count&&a.extra==b.extra&&a.color_domain==b.color_domain;
}
// Validates exact coverage, ordering and completion, without retaining pixels.
class Coverage {
    Page page_{};
    std::vector<std::uint32_t> next_x_,next_y_;
    std::uint32_t pages_{},chunks_{};
    std::uint64_t pixels_{};
    void complete_page(){
        if(next_x_.empty()||std::any_of(next_x_.begin(),next_x_.end(),
            [&](auto x){return x!=page_.width;})||std::any_of(next_y_.begin(),next_y_.end(),
            [&](auto y){return y!=page_.height;}))
            throw std::runtime_error("Incomplete typed TIFF page coverage");
    }
public:
    void accept(const BlockView& block){
        if(chunks_>=max_chunks)throw std::runtime_error("Typed TIFF chunk budget exceeded");
        const auto& p=block.page;const auto& r=block.region;
        if(!pages_||p.index!=page_.index){
            if(pages_)complete_page();
            if(p.index!=pages_||pages_>=Limits{}.pages)throw std::runtime_error("Typed TIFF page order mismatch");
            const auto n=multiply(p.width,p.height);
            if(pixels_>Limits{}.total_pixels||n>Limits{}.total_pixels-pixels_)
                throw std::runtime_error("Typed TIFF pixel budget exceeded");
            pixels_+=n;page_=p;next_x_.assign(p.height,0);next_y_.assign(p.width,0);++pages_;
        }else if(!same_page(p,page_))throw std::runtime_error("Typed TIFF page metadata changed");
        for(std::uint32_t y=r.y;y<r.y+r.height;++y){
            if(next_x_[y]!=r.x)throw std::runtime_error("Overlapping or missing typed TIFF region");
            next_x_[y]+=r.width;
        }
        for(std::uint32_t x=r.x;x<r.x+r.width;++x){
            if(next_y_[x]!=r.y)throw std::runtime_error("Out-of-order typed TIFF vertical region");
            next_y_[x]+=r.height;
        }
        ++chunks_;
    }
    void finish(std::span<const std::byte> raw){
        if(raw.size()!=footer_bytes||wire_read(raw,0)!=version||wire_read(raw,4)!=2||
            wire_read(raw,8)!=pages_||wire_read(raw,12)!=chunks_||!pages_||!chunks_)
            throw std::runtime_error("Typed TIFF completion mismatch");
        complete_page();
    }
    [[nodiscard]] std::uint32_t pages()const noexcept{return pages_;}
    [[nodiscard]] std::uint32_t chunks()const noexcept{return chunks_;}
};
// Sink views expire on return; all data is provisional until successful
// completion, coverage check and stable source audit.
std::uint32_t visit_in_worker(const std::filesystem::path& worker,const ArtifactExpectation& expected,
    const std::filesystem::path& workspace,const std::filesystem::path& source,
    const std::function<void(const BlockView&)>& sink,
    WorkerLimits limits={256*1024*1024,600000,WorkerIsolation::app_container},std::stop_token stop={},std::uint32_t codec=0);
} // namespace media::native_tiff
