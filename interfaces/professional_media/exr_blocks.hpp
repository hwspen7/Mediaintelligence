#pragma once
#include "execution_runtime/binary_protocol.hpp"
#include "image_processing/high_precision_color.hpp"
#include "system_security/worker_containment.hpp"
#include <algorithm>
#include <bit>
#include <functional>
#include <string_view>
#include <string>
#include <vector>

namespace media::native_exr {
inline constexpr std::uint32_t version=2,request_kind=12,response_kind=13;
inline constexpr std::size_t request_bytes=20,header_bytes=124,footer_bytes=20;
inline constexpr std::uint32_t chunk_limit=1048576,part_limit=256,record_limit=4194304;
inline constexpr std::uint32_t count_channel=0xffffffffu,counts_type=3;
inline constexpr std::size_t sample_bytes_limit=16u*1024u*1024u;
struct Chunk {
    std::uint32_t part{},index{},part_chunks{},storage{},level_x{},level_y{};
    std::int32_t x{},y{};
    std::uint32_t width{},height{},channels{};
    bool has_chromaticities{};
    std::array<float,8> chromaticities{};
    bool operator==(const Chunk&)const=default;
    bool deep()const noexcept{return storage==2||storage==3;}
};
struct Block {
    Chunk chunk;
    std::uint32_t channel{},type{},x_sampling{},y_sampling{},sample_width{},sample_height{},samples{};
    std::string_view name;
    std::span<const std::byte> data;
};
inline unsigned bytes_per_sample(std::uint32_t type){
    if(type==1)return 2;
    if(type==0||type==2||type==counts_type)return 4;
    throw std::runtime_error("Unknown native EXR sample type");
}
inline Block read_block(std::span<const std::byte> b){
    if(b.size()<header_bytes||wire_read(b,0)!=version||wire_read(b,4)!=1)
        throw std::runtime_error("Invalid native EXR block schema");
    Chunk c{wire_read(b,8),wire_read(b,12),wire_read(b,16),wire_read(b,20),wire_read(b,24),wire_read(b,28),
        std::bit_cast<std::int32_t>(wire_read(b,32)),std::bit_cast<std::int32_t>(wire_read(b,36)),
        wire_read(b,40),wire_read(b,44),wire_read(b,48)};
    const auto tagged=wire_read(b,88);
    if(tagged>1)throw std::runtime_error("Invalid EXR chromaticities flag");
    c.has_chromaticities=tagged==1;
    for(unsigned i=0;i<8;++i){
        c.chromaticities[i]=std::bit_cast<float>(wire_read(b,92+i*4));
        if(!std::isfinite(c.chromaticities[i])||(!tagged&&c.chromaticities[i]!=0.f))throw std::runtime_error("Invalid EXR chromaticities transport");
    }
    Block out{c,wire_read(b,52),wire_read(b,56),wire_read(b,60),wire_read(b,64),
        wire_read(b,68),wire_read(b,72),wire_read(b,76),{},{}};
    const auto name_size=wire_read(b,80),size=wire_read(b,84);
    const auto pixels=static_cast<std::uint64_t>(c.width)*c.height;
    if(c.part>=part_limit||!c.part_chunks||c.part_chunks>chunk_limit||c.index>=c.part_chunks||
        c.storage>3||c.level_x>31||c.level_y>31||!c.width||!c.height||c.width>65536||c.height>65536||
        pixels>4u*1024u*1024u||!c.channels||c.channels>64||name_size>255||
        size>sample_bytes_limit||static_cast<std::uint64_t>(header_bytes)+name_size+size!=b.size()||
        static_cast<std::uint64_t>(out.samples)*bytes_per_sample(out.type)!=size)
        throw std::runtime_error("Native EXR block exceeds policy");
    if(out.channel==count_channel){
        if(!c.deep()||out.type!=counts_type||name_size||out.samples!=pixels||
            out.sample_width!=c.width||out.sample_height!=c.height||out.x_sampling!=1||out.y_sampling!=1)
            throw std::runtime_error("Invalid EXR deep count block");
    }else{
        if(out.channel>=c.channels||out.type>2||!name_size||!out.x_sampling||!out.y_sampling||
            out.x_sampling>65536||out.y_sampling>65536||
            out.sample_width>c.width||out.sample_height>c.height||
            (c.deep()?(out.x_sampling!=1||out.y_sampling!=1||out.sample_width!=c.width||
                out.sample_height!=c.height):
                static_cast<std::uint64_t>(out.sample_width)*out.sample_height!=out.samples))
            throw std::runtime_error("Invalid native EXR channel layout");
    }
    out.name=std::string_view(reinterpret_cast<const char*>(b.data()+header_bytes),name_size);
    if(out.name.find('\0')!=std::string_view::npos)throw std::runtime_error("Invalid EXR channel name");
    out.data=b.subspan(header_bytes+name_size);
    return out;
}
inline std::size_t write_block(std::span<std::byte> b,const Block& v){
    const auto& c=v.chunk;
    if(v.name.size()>255||v.data.size()>sample_bytes_limit||
        b.size()<header_bytes+v.name.size()+v.data.size())
        throw std::runtime_error("EXR response mapping too small");
    const std::array<std::uint32_t,22> fields{version,1,c.part,c.index,c.part_chunks,c.storage,c.level_x,c.level_y,
        std::bit_cast<std::uint32_t>(c.x),std::bit_cast<std::uint32_t>(c.y),c.width,c.height,c.channels,
        v.channel,v.type,v.x_sampling,v.y_sampling,v.sample_width,v.sample_height,v.samples,
        static_cast<std::uint32_t>(v.name.size()),static_cast<std::uint32_t>(v.data.size())};
    for(std::size_t i=0;i<fields.size();++i)wire_write(b,i*4,fields[i]);
    wire_write(b,88,c.has_chromaticities?1u:0u);
    for(unsigned i=0;i<8;++i)wire_write(b,92+i*4,std::bit_cast<std::uint32_t>(c.chromaticities[i]));
    for(std::size_t i=0;i<v.name.size();++i)b[header_bytes+i]=static_cast<std::byte>(v.name[i]);
    std::copy(v.data.begin(),v.data.end(),b.begin()+static_cast<std::ptrdiff_t>(header_bytes+v.name.size()));
    const auto size=header_bytes+v.name.size()+v.data.size();
    static_cast<void>(read_block(b.first(size)));
    return size;
}
struct Summary {std::uint32_t parts{},chunks{},records{};};
class Coverage {
    Chunk current_{};
    std::vector<bool> seen_;
    std::vector<std::string> names_;
    std::vector<std::uint32_t> types_;
    Summary summary_;
    std::uint32_t next_channel_{},seen_count_{};
    std::uint64_t deep_samples_{},bytes_{};
    bool active_{},counts_{};
    void complete_chunk(){
        if(active_&&(next_channel_!=current_.channels||(current_.deep()&&!counts_)))
            throw std::runtime_error("Incomplete EXR channel coverage");
    }
    void complete_part(){
        complete_chunk();
        if(active_&&seen_count_!=current_.part_chunks)
            throw std::runtime_error("Incomplete EXR chunk coverage");
    }
public:
    void accept(const Block& b){
        const auto& c=b.chunk;
        if(summary_.records>=record_limit||b.data.size()>16ull*1024*1024*1024-bytes_)
            throw std::runtime_error("EXR cumulative response budget");
        if(!active_||current_.part!=c.part||current_.index!=c.index){
            complete_chunk();
            if(!active_||current_.part!=c.part){
                complete_part();
                if(c.part!=summary_.parts||summary_.parts>=part_limit)
                    throw std::runtime_error("EXR part order mismatch");
                ++summary_.parts;
                seen_.assign(c.part_chunks,false);seen_count_=0;
                names_.assign(c.channels,{});types_.assign(c.channels,0);
            }else if(current_.part_chunks!=c.part_chunks||current_.storage!=c.storage||current_.channels!=c.channels||current_.has_chromaticities!=c.has_chromaticities||current_.chromaticities!=c.chromaticities)
                throw std::runtime_error("EXR part metadata changed");
            if(seen_[c.index]||summary_.chunks>=chunk_limit)
                throw std::runtime_error("Duplicate or excessive EXR chunks");
            seen_[c.index]=true;++seen_count_;++summary_.chunks;
            current_=c;active_=true;next_channel_=0;counts_=false;deep_samples_=0;
        }else if(current_!=c)throw std::runtime_error("EXR chunk metadata changed");
        if(b.channel==count_channel){
            if(counts_||next_channel_)throw std::runtime_error("Unexpected EXR deep count block");
            for(std::size_t i=0;i<b.data.size();i+=4){
                const auto count=wire_read(b.data,i);
                if(count>65536||deep_samples_>sample_bytes_limit/2-count)
                    throw std::runtime_error("EXR deep sample budget");
                deep_samples_+=count;
            }
            counts_=true;
        }else{
            if(b.channel!=next_channel_||(c.deep()&&(!counts_||b.samples!=deep_samples_)))
                throw std::runtime_error("EXR channel or deep sample coverage mismatch");
            if(seen_count_==1){
                names_[b.channel]=b.name;types_[b.channel]=b.type;
                if(std::find(names_.begin(),names_.begin()+static_cast<std::ptrdiff_t>(b.channel),b.name)!=
                    names_.begin()+static_cast<std::ptrdiff_t>(b.channel))
                    throw std::runtime_error("Duplicate EXR channel names");
            }else if(names_[b.channel]!=b.name||types_[b.channel]!=b.type)
                throw std::runtime_error("EXR channel metadata changed");
            ++next_channel_;
        }
        bytes_+=b.data.size();++summary_.records;
    }
    Summary finish(std::span<const std::byte> b){
        complete_part();
        if(!active_||b.size()!=footer_bytes||wire_read(b,0)!=version||wire_read(b,4)!=2||
            wire_read(b,8)!=summary_.parts||wire_read(b,12)!=summary_.chunks||
            wire_read(b,16)!=summary_.records)
            throw std::runtime_error("EXR completion evidence mismatch");
        return summary_;
    }
};
Summary visit_in_worker(const std::filesystem::path& worker,const ArtifactExpectation& expected,
    const std::filesystem::path& workspace,const std::filesystem::path& source,
    const std::function<void(const Block&)>& sink,
    WorkerLimits limits={256*1024*1024,600000,WorkerIsolation::app_container},std::stop_token stop={});
}
