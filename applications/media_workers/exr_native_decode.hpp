#pragma once
#include "professional_media/exr_blocks.hpp"
#include <OpenEXR/openexr.h>
#include <windows.h>
#include <mutex>
#include <limits>
#include <string>
#include <vector>

namespace media_worker::exr {
namespace protocol=media::native_exr;
inline constexpr std::uint64_t source_limit=16ull*1024*1024*1024;
inline constexpr std::uint64_t chunk_bytes_limit=32ull*1024*1024;
inline thread_local std::array<char,384> last_error{};
inline thread_local exr_result_t last_status=EXR_ERR_SUCCESS;
inline void check(exr_result_t status,const char* operation){
    if(status!=EXR_ERR_SUCCESS){
        std::string message=std::string(operation)+" ("+exr_get_error_code_as_string(status)+")";
        if(last_status==status&&last_error[0])message+=": "+std::string(last_error.data());
        throw std::runtime_error(message);
    }
    last_error.fill(0);last_status=EXR_ERR_SUCCESS;
}
struct Source {
    HANDLE handle;
    std::uint64_t length;
    std::mutex mutex;
    Source(HANDLE h,std::uint64_t n):handle(h),length(n){}
};
inline std::int64_t size(exr_const_context_t,void* user){
    return static_cast<std::int64_t>(static_cast<Source*>(user)->length);
}
inline std::int64_t read(exr_const_context_t,void* user,void* data,std::uint64_t requested,
    std::uint64_t offset,exr_stream_error_func_ptr_t){
    auto& s=*static_cast<Source*>(user);
    try{
        std::lock_guard lock(s.mutex);
        if(offset>s.length||(!data&&requested))return -1;
        const auto length=std::min(requested,s.length-offset);
        LARGE_INTEGER at{};at.QuadPart=static_cast<LONGLONG>(offset);
        if(!SetFilePointerEx(s.handle,at,nullptr,FILE_BEGIN))return -1;
        auto* dst=static_cast<std::byte*>(data);
        std::uint64_t done=0;
        while(done<length){
            const auto n=static_cast<DWORD>(std::min<std::uint64_t>(length-done,1024u*1024u));
            DWORD actual=0;
            if(!ReadFile(s.handle,dst+static_cast<std::size_t>(done),n,&actual,nullptr)||actual!=n)return -1;
            done+=actual;
        }
        return static_cast<std::int64_t>(done);
    }catch(...){return -1;}
}
inline void error_callback(exr_const_context_t,exr_result_t status,const char* message){
    last_error.fill(0);last_status=status;
    if(message)for(std::size_t i=0;i+1<last_error.size()&&message[i];++i){
        const auto ch=static_cast<unsigned char>(message[i]);
        last_error[i]=ch>=32&&ch<=126?static_cast<char>(ch):' ';
    }
}
struct Context {
    exr_context_t handle{};
    ~Context(){if(handle)static_cast<void>(exr_finish(&handle));}
};
struct Pipeline {
    exr_const_context_t context;
    exr_decode_pipeline_t pipe{};
    bool initialized{};
    explicit Pipeline(exr_const_context_t c):context(c){pipe.pipe_size=sizeof(pipe);}
    ~Pipeline(){if(initialized)static_cast<void>(exr_decoding_destroy(context,&pipe));}
};
struct Buffers {
    std::vector<std::vector<std::uint8_t>> channels;
    std::uint32_t deep_samples{};
    bool allocated{};
};
inline exr_result_t allocate_deep(exr_decode_pipeline_t* p){
    try{
        auto& output=*static_cast<Buffers*>(p->decoding_user_data);
        if(!p->sample_count_valid||!p->sample_count_table||p->chunk.width<=0||p->chunk.height<=0)
            return EXR_ERR_INVALID_SAMPLE_DATA;
        const auto pixels=static_cast<std::uint64_t>(p->chunk.width)*p->chunk.height;
        if(pixels>4u*1024u*1024u)return EXR_ERR_INVALID_SAMPLE_DATA;
        std::uint64_t count=0;
        for(std::size_t i=0;i<static_cast<std::size_t>(pixels);++i){
            const auto n=p->sample_count_table[i];
            if(n<0||n>65536||count>protocol::sample_bytes_limit/2-static_cast<unsigned>(n))
                return EXR_ERR_INVALID_SAMPLE_DATA;
            count+=static_cast<unsigned>(n);
        }
        if(count!=static_cast<std::uint64_t>(p->sample_count_table[pixels]))
            return EXR_ERR_INVALID_SAMPLE_DATA;
        std::uint64_t total=0;
        for(int i=0;i<p->channel_count;++i){
            auto& channel=p->channels[i];
            if(channel.x_samples!=1||channel.y_samples!=1||channel.bytes_per_element<=0)
                return EXR_ERR_INVALID_SAMPLE_DATA;
            const auto bytes=count*static_cast<unsigned>(channel.bytes_per_element);
            if(bytes>protocol::sample_bytes_limit||bytes>chunk_bytes_limit-total)
                return EXR_ERR_OUT_OF_MEMORY;
            total+=bytes;
            auto& buffer=output.channels[static_cast<std::size_t>(i)];
            buffer.resize(static_cast<std::size_t>(bytes));
            channel.decode_to_ptr=buffer.empty()?nullptr:buffer.data();
        }
        if(total!=p->chunk.unpacked_size)return EXR_ERR_INVALID_SAMPLE_DATA;
        output.deep_samples=static_cast<std::uint32_t>(count);
        output.allocated=true;
        return EXR_ERR_SUCCESS;
    }catch(...){return EXR_ERR_OUT_OF_MEMORY;}
}
template<class Sink>
void decode_chunk(exr_const_context_t ctx,int part,int declared,exr_storage_t storage,
    const exr_chunk_info_t& chunk,Sink&& sink){
    if(chunk.idx<0||chunk.idx>=declared||chunk.width<=0||chunk.height<=0||
        static_cast<std::uint64_t>(chunk.width)*chunk.height>4u*1024u*1024u||
        chunk.packed_size>chunk_bytes_limit||chunk.unpacked_size>chunk_bytes_limit||
        chunk.sample_count_table_size>protocol::sample_bytes_limit)
        throw std::runtime_error("EXR chunk extent exceeds decoder policy");
    Pipeline decoder(ctx);
    check(exr_decoding_initialize(ctx,part,&chunk,&decoder.pipe),"Initialize EXR chunk decoder");
    decoder.initialized=true;
    auto& p=decoder.pipe;
    if(p.channel_count<=0||p.channel_count>64)throw std::runtime_error("EXR channel count exceeds policy");
    const protocol::Chunk meta{static_cast<std::uint32_t>(part),static_cast<std::uint32_t>(chunk.idx),
        static_cast<std::uint32_t>(declared),static_cast<std::uint32_t>(storage),chunk.level_x,chunk.level_y,
        chunk.start_x,chunk.start_y,static_cast<std::uint32_t>(chunk.width),static_cast<std::uint32_t>(chunk.height),
        static_cast<std::uint32_t>(p.channel_count)};
    Buffers buffers;
    buffers.channels.resize(static_cast<std::size_t>(p.channel_count));
    std::uint64_t total=0;
    for(int i=0;i<p.channel_count;++i){
        auto& c=p.channels[i];
        if(!c.channel_name||std::string_view(c.channel_name).empty()||std::string_view(c.channel_name).size()>255||
            c.data_type>2||c.bytes_per_element!=static_cast<int>(protocol::bytes_per_sample(c.data_type))||
            c.width<0||c.height<0||c.width>chunk.width||c.height>chunk.height||c.x_samples<=0||c.y_samples<=0)
            throw std::runtime_error("Unsupported EXR channel representation");
        c.user_data_type=c.data_type;c.user_bytes_per_element=c.bytes_per_element;
        c.user_pixel_stride=c.bytes_per_element;
        c.user_line_stride=c.width*c.bytes_per_element;
        if(!meta.deep()){
            const auto bytes=static_cast<std::uint64_t>(c.width)*c.height*static_cast<unsigned>(c.bytes_per_element);
            if(bytes>protocol::sample_bytes_limit||bytes>chunk_bytes_limit-total)
                throw std::runtime_error("EXR channel allocation exceeds policy");
            total+=bytes;
            auto& out=buffers.channels[static_cast<std::size_t>(i)];
            out.resize(static_cast<std::size_t>(bytes));
            c.decode_to_ptr=out.empty()?nullptr:out.data();
        }
    }
    if(meta.deep()){
        p.decode_flags=EXR_DECODE_SAMPLE_COUNTS_AS_INDIVIDUAL;
        p.decoding_user_data=&buffers;
        p.realloc_nonimage_data_fn=&allocate_deep;
    }else if(total!=chunk.unpacked_size)
        throw std::runtime_error("EXR uncompressed sample extent mismatch");
    check(exr_decoding_choose_default_routines(ctx,part,&p),"Select EXR native sample decoder");
    check(exr_decoding_run(ctx,part,&p),"Decode native EXR chunk");
    if(meta.deep()){
        if(!buffers.allocated||!p.sample_count_valid||!p.sample_count_table)
            throw std::runtime_error("EXR deep sample counts unavailable");
        const auto pixels=meta.width*meta.height;
        sink(protocol::Block{meta,protocol::count_channel,protocol::counts_type,1,1,
            meta.width,meta.height,pixels,{},
            std::as_bytes(std::span<const std::int32_t>(p.sample_count_table,pixels))});
    }
    for(int i=0;i<p.channel_count;++i){
        const auto& c=p.channels[i];const auto& values=buffers.channels[static_cast<std::size_t>(i)];
        const auto sw=meta.deep()?meta.width:static_cast<std::uint32_t>(c.width);
        const auto sh=meta.deep()?meta.height:static_cast<std::uint32_t>(c.height);
        sink(protocol::Block{meta,static_cast<std::uint32_t>(i),c.data_type,
            static_cast<std::uint32_t>(c.x_samples),static_cast<std::uint32_t>(c.y_samples),sw,sh,
            meta.deep()?buffers.deep_samples:sw*sh,c.channel_name,std::as_bytes(std::span(values))});
    }
}
template<class Sink>
protocol::Summary decode(HANDLE handle,std::uint64_t length,Sink&& sink){
    static_assert(std::endian::native==std::endian::little);
    if(!handle||length<8||length>source_limit)throw std::runtime_error("Invalid EXR source length");
    LARGE_INTEGER size_value{};
    if(GetFileType(handle)!=FILE_TYPE_DISK||!GetFileSizeEx(handle,&size_value)||size_value.QuadPart<0||
        static_cast<std::uint64_t>(size_value.QuadPart)!=length)
        throw std::runtime_error("EXR inherited handle mismatch");
    Source source(handle,length);
    Context context;
    exr_context_initializer_t init=EXR_DEFAULT_CONTEXT_INITIALIZER;
    init.user_data=&source;init.read_fn=&read;init.size_fn=&size;init.error_handler_fn=&error_callback;
    init.max_image_width=65536;init.max_image_height=65536;
    init.max_tile_width=4096;init.max_tile_height=4096;
    init.flags=EXR_CONTEXT_FLAG_STRICT_HEADER|EXR_CONTEXT_FLAG_DISABLE_CHUNK_RECONSTRUCTION;
    last_error.fill(0);last_status=EXR_ERR_SUCCESS;
    check(exr_start_read(&context.handle,"inherited-read-only-exr",&init),"Open native EXR");
    int parts=0;check(exr_get_count(context.handle,&parts),"Read EXR part count");
    if(parts<=0||parts>static_cast<int>(protocol::part_limit))throw std::runtime_error("EXR part budget");
    protocol::Coverage coverage;
    protocol::Summary count{static_cast<std::uint32_t>(parts),0,0};
    for(int part=0;part<parts;++part){
        exr_storage_t storage{};
        check(exr_get_storage(context.handle,part,&storage),"Read EXR storage mode");
        if(storage!=EXR_STORAGE_SCANLINE&&storage!=EXR_STORAGE_TILED&&
            storage!=EXR_STORAGE_DEEP_SCANLINE&&storage!=EXR_STORAGE_DEEP_TILED)
            throw std::runtime_error("Unknown EXR storage mode");
        std::int32_t declared=0;
        check(exr_get_chunk_count(context.handle,part,&declared),"Read EXR chunk count");
        if(declared<=0||static_cast<std::uint32_t>(declared)>protocol::chunk_limit-count.chunks)
            throw std::runtime_error("EXR chunk count exceeds policy");
        exr_attr_chromaticities_t chroma{};
        const auto color_status=exr_attr_get_chromaticities(context.handle,part,"chromaticities",&chroma);
        if(color_status!=EXR_ERR_SUCCESS&&color_status!=EXR_ERR_NO_ATTR_BY_NAME)check(color_status,"Read EXR chromaticities");
        const bool tagged=color_status==EXR_ERR_SUCCESS;
        const std::array<float,8> xy=tagged?std::array<float,8>{chroma.red_x,chroma.red_y,chroma.green_x,chroma.green_y,chroma.blue_x,chroma.blue_y,chroma.white_x,chroma.white_y}:std::array<float,8>{};
        unsigned actual=0;
        const auto consume=[&](const exr_chunk_info_t& c){
            if(actual>=static_cast<unsigned>(declared))throw std::runtime_error("EXR chunk enumeration overflow");
            decode_chunk(context.handle,part,declared,storage,c,[&](const protocol::Block& b){
                auto tagged_block=b;tagged_block.chunk.has_chromaticities=tagged;tagged_block.chunk.chromaticities=xy;
                coverage.accept(tagged_block);sink(tagged_block);++count.records;
            });
            ++actual;++count.chunks;
        };
        if(storage==EXR_STORAGE_SCANLINE||storage==EXR_STORAGE_DEEP_SCANLINE){
            exr_attr_box2i_t window{};
            check(exr_get_data_window(context.handle,part,&window),"Read EXR data window");
            const auto w=static_cast<std::int64_t>(window.max.x)-window.min.x+1;
            const auto h=static_cast<std::int64_t>(window.max.y)-window.min.y+1;
            if(w<=0||h<=0||w>65536||h>65536)throw std::runtime_error("EXR scanline extent");
            for(std::int64_t y=window.min.y;y<=window.max.y;){
                exr_chunk_info_t c{};
                check(exr_read_scanline_chunk_info(context.handle,part,static_cast<int>(y),&c),"Read EXR scanline chunk");
                if(c.start_y!=y||c.width!=w||c.height<=0||c.height>window.max.y-y+1)
                    throw std::runtime_error("EXR scanline coverage mismatch");
                consume(c);y+=c.height;
            }
        }else{
            std::int32_t levels_x=0,levels_y=0;
            std::uint32_t tw=0,th=0;
            exr_tile_level_mode_t mode{};exr_tile_round_mode_t rounding{};
            check(exr_get_tile_descriptor(context.handle,part,&tw,&th,&mode,&rounding),"Read EXR tile descriptor");
            check(exr_get_tile_levels(context.handle,part,&levels_x,&levels_y),"Read EXR tile levels");
            if(!tw||!th||levels_x<=0||levels_y<=0||levels_x>32||levels_y>32||mode>EXR_TILE_RIPMAP_LEVELS)
                throw std::runtime_error("EXR tile level extent");
            for(int ly=0;ly<levels_y;++ly)for(int lx=0;lx<levels_x;++lx){
                if((mode==EXR_TILE_ONE_LEVEL&&(lx||ly))||(mode==EXR_TILE_MIPMAP_LEVELS&&lx!=ly))continue;
                std::int32_t nx=0,ny=0,w=0,h=0;
                check(exr_get_tile_counts(context.handle,part,lx,ly,&nx,&ny),"Read EXR tile count");
                check(exr_get_level_sizes(context.handle,part,lx,ly,&w,&h),"Read EXR level dimensions");
                if(nx<=0||ny<=0||w<=0||h<=0||w>65536||h>65536||
                    static_cast<std::uint64_t>(nx)!=(static_cast<std::uint64_t>(w)+tw-1)/tw||
                    static_cast<std::uint64_t>(ny)!=(static_cast<std::uint64_t>(h)+th-1)/th||
                    static_cast<std::uint64_t>(nx)*ny>static_cast<unsigned>(declared)-actual)
                    throw std::runtime_error("EXR tile level coverage extent");
                for(int ty=0;ty<ny;++ty)for(int tx=0;tx<nx;++tx){
                    exr_chunk_info_t c{};
                    check(exr_read_tile_chunk_info(context.handle,part,tx,ty,lx,ly,&c),"Read EXR tile chunk");
                    const auto ew=std::min<std::uint64_t>(tw,static_cast<std::uint64_t>(w)-static_cast<std::uint64_t>(tx)*tw);
                    const auto eh=std::min<std::uint64_t>(th,static_cast<std::uint64_t>(h)-static_cast<std::uint64_t>(ty)*th);
                    if(c.start_x!=tx||c.start_y!=ty||c.level_x!=lx||c.level_y!=ly||
                        c.width<=0||c.height<=0||static_cast<std::uint64_t>(c.width)!=ew||
                        static_cast<std::uint64_t>(c.height)!=eh)
                        throw std::runtime_error("EXR tile geometry mismatch");
                    consume(c);
                }
            }
        }
        if(actual!=static_cast<unsigned>(declared))throw std::runtime_error("EXR part chunk count mismatch");
    }
    std::array<std::byte,protocol::footer_bytes> footer{};
    media::wire_write(footer,0,protocol::version);media::wire_write(footer,4,2);
    media::wire_write(footer,8,count.parts);media::wire_write(footer,12,count.chunks);media::wire_write(footer,16,count.records);
    static_cast<void>(coverage.finish(footer));
    check(exr_finish(&context.handle),"Finish EXR decode");
    return count;
}
template<class Publish>
std::size_t request(std::span<const std::byte> request_data,std::span<std::byte> output,Publish&& publish){
    if(request_data.size()!=protocol::request_bytes||media::wire_read(request_data,0)!=protocol::version)
        throw std::runtime_error("Invalid EXR worker request");
    const auto u64=[&](std::size_t at){return media::wire_read(request_data,at)|
        (static_cast<std::uint64_t>(media::wire_read(request_data,at+4))<<32);};
    const auto handle=u64(4),length=u64(12);
    if(!handle||handle>std::numeric_limits<std::uintptr_t>::max())throw std::runtime_error("Invalid EXR source handle");
    const auto summary=decode(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle)),length,
        [&](const protocol::Block& b){publish(protocol::write_block(output,b));});
    media::wire_write(output,0,protocol::version);media::wire_write(output,4,2);
    media::wire_write(output,8,summary.parts);media::wire_write(output,12,summary.chunks);
    media::wire_write(output,16,summary.records);
    return protocol::footer_bytes;
}
}
