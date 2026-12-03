#pragma once
#include "execution_runtime/binary_protocol.hpp"
#include "system_security/worker_containment.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <vector>

namespace media::native_raw {
inline constexpr std::uint32_t request_kind=14,response_kind=15,version=1;
inline constexpr std::size_t request_bytes=20,metadata_header=160,block_header=24,footer_bytes=20;
inline constexpr std::size_t chunk_bytes=4u*1024u*1024u;
inline constexpr std::uint64_t source_limit=1024ull*1024*1024,sample_limit=64ull*1024*1024;
struct Metadata {
    std::uint32_t width{},height{},left{},top{},active_width{},active_height{},bits{},format{},filters{},colors{},flip{};
    std::uint32_t black{},white{},black_width{},black_height{};
    std::array<std::uint32_t,4> channel_black{};
    std::array<float,4> camera_wb{},daylight_wb{};
    std::array<std::uint8_t,36> xtrans{};
    std::vector<std::uint32_t> black_pattern;
};
inline void validate(const Metadata& m){
    if(!m.width||!m.height||!m.active_width||!m.active_height||
        m.left>=m.width||m.top>=m.height||m.active_width>m.width-m.left||m.active_height>m.height-m.top||
        !m.colors||m.colors>4||m.flip>7||
        !((m.bits==16&&m.format==1)||(m.bits==32&&m.format==3))||
        static_cast<std::uint64_t>(m.width)*m.height>sample_limit||
        static_cast<std::uint64_t>(m.width)*m.height*(m.bits/8)>128ull*1024*1024||
        static_cast<std::uint64_t>(m.black_width)*m.black_height!=m.black_pattern.size()||
        m.black_pattern.size()>4096)
        throw std::runtime_error("Invalid RAW mosaic metadata");
    for(auto x:m.camera_wb)if(!std::isfinite(x))throw std::runtime_error("Invalid RAW camera white balance");
    for(auto x:m.daylight_wb)if(!std::isfinite(x))throw std::runtime_error("Invalid RAW daylight white balance");
    if(m.filters==9)for(auto x:m.xtrans)if(x>=m.colors)throw std::runtime_error("Invalid X-Trans channel");
}
inline std::size_t write_metadata(std::span<std::byte> out,const Metadata& m){
    validate(m);
    const auto bytes=metadata_header+m.black_pattern.size()*4;
    if(out.size()<bytes)throw std::runtime_error("RAW metadata exceeds mapping");
    const std::array<std::uint32_t,21> fields{version,1,m.width,m.height,m.left,m.top,m.active_width,m.active_height,
        m.bits,m.format,m.filters,m.colors,m.flip,m.black,m.white,m.black_width,m.black_height,
        m.channel_black[0],m.channel_black[1],m.channel_black[2],m.channel_black[3]};
    for(std::size_t i=0;i<fields.size();++i)wire_write(out,i*4,fields[i]);
    for(unsigned i=0;i<4;++i){
        wire_write(out,84+i*4,std::bit_cast<std::uint32_t>(m.camera_wb[i]));
        wire_write(out,100+i*4,std::bit_cast<std::uint32_t>(m.daylight_wb[i]));
    }
    for(std::size_t i=0;i<m.xtrans.size();++i)out[116+i]=static_cast<std::byte>(m.xtrans[i]);
    wire_write(out,152,static_cast<std::uint32_t>(m.black_pattern.size()));wire_write(out,156,0);
    for(std::size_t i=0;i<m.black_pattern.size();++i)wire_write(out,metadata_header+i*4,m.black_pattern[i]);
    return bytes;
}
inline Metadata read_metadata(std::span<const std::byte> in){
    if(in.size()<metadata_header||wire_read(in,0)!=version||wire_read(in,4)!=1||wire_read(in,156))
        throw std::runtime_error("Invalid RAW metadata schema");
    Metadata m;
    m.width=wire_read(in,8);m.height=wire_read(in,12);m.left=wire_read(in,16);m.top=wire_read(in,20);
    m.active_width=wire_read(in,24);m.active_height=wire_read(in,28);m.bits=wire_read(in,32);m.format=wire_read(in,36);
    m.filters=wire_read(in,40);m.colors=wire_read(in,44);m.flip=wire_read(in,48);
    m.black=wire_read(in,52);m.white=wire_read(in,56);m.black_width=wire_read(in,60);m.black_height=wire_read(in,64);
    for(unsigned i=0;i<4;++i){
        m.channel_black[i]=wire_read(in,68+i*4);
        m.camera_wb[i]=std::bit_cast<float>(wire_read(in,84+i*4));
        m.daylight_wb[i]=std::bit_cast<float>(wire_read(in,100+i*4));
    }
    for(std::size_t i=0;i<m.xtrans.size();++i)m.xtrans[i]=std::to_integer<std::uint8_t>(in[116+i]);
    const auto count=wire_read(in,152);
    if(count>4096||in.size()!=metadata_header+static_cast<std::size_t>(count)*4)
        throw std::runtime_error("RAW black pattern extent");
    m.black_pattern.resize(count);
    for(std::size_t i=0;i<count;++i)m.black_pattern[i]=wire_read(in,metadata_header+i*4);
    validate(m);return m;
}
struct Block {std::uint32_t first_row{},rows{};std::span<const std::byte> samples;};
inline std::size_t write_block(std::span<std::byte> out,const Metadata& m,const Block& b){
    const auto size=static_cast<std::uint64_t>(m.width)*b.rows*(m.bits/8);
    if(!b.rows||b.first_row>=m.height||b.rows>m.height-b.first_row||
        size>chunk_bytes||b.samples.size()!=size||out.size()<block_header+size)
        throw std::runtime_error("RAW block extent mismatch");
    wire_write(out,0,version);wire_write(out,4,2);wire_write(out,8,b.first_row);wire_write(out,12,b.rows);
    wire_write(out,16,m.width);wire_write(out,20,static_cast<std::uint32_t>(size));
    std::copy(b.samples.begin(),b.samples.end(),out.begin()+block_header);
    return block_header+static_cast<std::size_t>(size);
}
inline Block read_block(std::span<const std::byte> in,const Metadata& m){
    if(in.size()<block_header||wire_read(in,0)!=version||wire_read(in,4)!=2||wire_read(in,16)!=m.width)
        throw std::runtime_error("Invalid RAW block schema");
    const auto y=wire_read(in,8),rows=wire_read(in,12),bytes=wire_read(in,20);
    if(!rows||y>=m.height||rows>m.height-y||bytes>chunk_bytes||bytes!=in.size()-block_header||
        static_cast<std::uint64_t>(m.width)*rows*(m.bits/8)!=bytes)
        throw std::runtime_error("Invalid RAW block geometry");
    return {y,rows,in.subspan(block_header)};
}
class Coverage {
    Metadata meta_;
    std::uint32_t rows_{},chunks_{};
    bool initialized_{};
public:
    void initialize(std::span<const std::byte> in){
        if(initialized_)throw std::runtime_error("Duplicate RAW metadata");
        meta_=read_metadata(in);initialized_=true;
    }
    Block accept(std::span<const std::byte> in){
        if(!initialized_)throw std::runtime_error("RAW samples before metadata");
        const auto block=read_block(in,meta_);
        if(block.first_row!=rows_)throw std::runtime_error("RAW missing or duplicate rows");
        rows_+=block.rows;++chunks_;return block;
    }
    [[nodiscard]] const Metadata& metadata()const{return meta_;}
    void finish(std::span<const std::byte> in)const{
        if(!initialized_||rows_!=meta_.height||!chunks_||in.size()!=footer_bytes||
            wire_read(in,0)!=version||wire_read(in,4)!=3||wire_read(in,8)!=rows_||
            wire_read(in,12)!=chunks_||wire_read(in,16)!=meta_.width)
            throw std::runtime_error("Incomplete RAW sensor coverage");
    }
};
Metadata visit_in_worker(const std::filesystem::path& worker,const ArtifactExpectation& expected,
    const std::filesystem::path& workspace,const std::filesystem::path& source,
    const std::function<void(const Metadata&,const Block&)>& sink,
    WorkerLimits limits={256*1024*1024,600000,WorkerIsolation::app_container},std::stop_token stop={});
}
