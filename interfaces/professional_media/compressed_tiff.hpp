#pragma once
#include "image_processing/native_tiff.hpp"
#include <tiffio.h>
#include <bit>
#include <cstdarg>
#include <cstring>
#include <functional>
#include <memory>

namespace media::native_tiff {
using ReadAt=std::function<void(std::uint64_t,std::span<std::byte>)>;
namespace compressed_detail {
struct Source {
    const ReadAt& read;
    std::uint64_t length{},position{};
    bool failed{};
    Source(const ReadAt& r,std::uint64_t n):read(r),length(n){}
    static tmsize_t read_cb(thandle_t h,void* data,tmsize_t n){
        auto& s=*static_cast<Source*>(h);
        if(n<0||(!data&&n)||s.failed)return -1;
        try{
            const auto bytes=std::min<std::uint64_t>(static_cast<std::uint64_t>(n),s.length-s.position);
            if(bytes){
                s.read(s.position,{static_cast<std::byte*>(data),static_cast<std::size_t>(bytes)});
                s.position+=bytes;
            }
            return static_cast<tmsize_t>(bytes);
        }catch(...){s.failed=true;return -1;}
    }
    static tmsize_t write_cb(thandle_t,void*,tmsize_t){return -1;}
    static toff_t seek_cb(thandle_t h,toff_t offset,int origin){
        auto& s=*static_cast<Source*>(h);
        if(s.failed)return static_cast<toff_t>(-1);
        std::uint64_t position=0;
        if(origin==SEEK_SET){position=offset;}
        else if(origin==SEEK_CUR||origin==SEEK_END){
            const auto base=origin==SEEK_CUR?s.position:s.length;
            const auto delta=std::bit_cast<std::int64_t>(static_cast<std::uint64_t>(offset));
            if(delta<0){
                const auto magnitude=static_cast<std::uint64_t>(-(delta+1))+1;
                if(magnitude>base)return static_cast<toff_t>(-1);
                position=base-magnitude;
            }else{
                if(static_cast<std::uint64_t>(delta)>s.length-base)return static_cast<toff_t>(-1);
                position=base+static_cast<std::uint64_t>(delta);
            }
        }else return static_cast<toff_t>(-1);
        if(position>s.length)return static_cast<toff_t>(-1);
        s.position=position;return position;
    }
    static int close_cb(thandle_t){return 0;}
    static toff_t size_cb(thandle_t h){return static_cast<Source*>(h)->length;}
    static int map_cb(thandle_t,void**,toff_t*){return 0;}
    static void unmap_cb(thandle_t,void*,toff_t){}
    static int error_cb(TIFF*,void* user,const char*,const char*,va_list){
        static_cast<Source*>(user)->failed=true;return 1;
    }
    static int warning_cb(TIFF*,void*,const char*,const char*,va_list){return 1;}
};
inline constexpr std::uint64_t block_limit=32ull*1024*1024;
inline void validate_raw_extent(TIFF* image,std::uint32_t block,std::uint64_t length){
    int e1=0,e2=0;
    const auto at=TIFFGetStrileOffsetWithErr(image,block,&e1);
    const auto bytes=TIFFGetStrileByteCountWithErr(image,block,&e2);
    if(e1||e2||at<8||at>length||!bytes||bytes>length-at||bytes>block_limit)
        throw std::runtime_error("Invalid compressed TIFF encoded block extent");
}
inline bool allowed_codec(std::uint16_t codec){
    return codec==COMPRESSION_NONE||codec==COMPRESSION_LZW||codec==COMPRESSION_PACKBITS||
        codec==COMPRESSION_ADOBE_DEFLATE||codec==COMPRESSION_DEFLATE||
        codec==COMPRESSION_ZSTD||codec==COMPRESSION_LZMA;
}
}
template<class Sink>
std::uint32_t decode_compressed(std::uint64_t length,const ReadAt& read,Sink&& sink,Limits limits={}){
    using namespace compressed_detail;
    static_assert(std::endian::native==std::endian::little);
    if(!read||length<8||length>limits.source_bytes||!limits.chunk_bytes||
        limits.chunk_bytes>4u*1024u*1024u||!limits.pages||!limits.blocks)
        throw std::runtime_error("Compressed TIFF source budget invalid");
    Source source(read,length);
    std::unique_ptr<TIFFOpenOptions,decltype(&TIFFOpenOptionsFree)> options(
        TIFFOpenOptionsAlloc(),&TIFFOpenOptionsFree);
    if(!options)throw std::runtime_error("Cannot allocate TIFF options");
    TIFFOpenOptionsSetMaxSingleMemAlloc(options.get(),static_cast<tmsize_t>(64u*1024u*1024u));
    TIFFOpenOptionsSetErrorHandlerExtR(options.get(),&Source::error_cb,&source);
    TIFFOpenOptionsSetWarningHandlerExtR(options.get(),&Source::warning_cb,&source);
    std::unique_ptr<TIFF,decltype(&TIFFClose)> image(TIFFClientOpenExt("inherited-read-only-tiff","rm",
        &source,&Source::read_cb,&Source::write_cb,&Source::seek_cb,&Source::close_cb,&Source::size_cb,
        &Source::map_cb,&Source::unmap_cb,options.get()),&TIFFClose);
    if(!image||source.failed)throw std::runtime_error("Cannot open native compressed TIFF");
    auto* t=image.get();
    std::uint64_t work=0,blocks=0;
    std::uint32_t page_index=0;
    std::set<std::uint64_t> directories;
    do{
        if(source.failed||page_index>=limits.pages||!directories.insert(TIFFCurrentDirOffset(t)).second)
            throw std::runtime_error("Invalid or cyclic compressed TIFF directory");
        std::uint32_t w=0,h=0;
        std::uint16_t channels=0,bits=0,format=0,photo=0,orientation=0,planar=0,compression=0;
        if(!TIFFGetField(t,TIFFTAG_IMAGEWIDTH,&w)||!TIFFGetField(t,TIFFTAG_IMAGELENGTH,&h)||
            !TIFFGetFieldDefaulted(t,TIFFTAG_SAMPLESPERPIXEL,&channels)||
            !TIFFGetFieldDefaulted(t,TIFFTAG_BITSPERSAMPLE,&bits)||
            !TIFFGetFieldDefaulted(t,TIFFTAG_SAMPLEFORMAT,&format)||
            !TIFFGetField(t,TIFFTAG_PHOTOMETRIC,&photo)||
            !TIFFGetFieldDefaulted(t,TIFFTAG_ORIENTATION,&orientation)||
            !TIFFGetFieldDefaulted(t,TIFFTAG_PLANARCONFIG,&planar)||
            !TIFFGetFieldDefaulted(t,TIFFTAG_COMPRESSION,&compression))
            throw std::runtime_error("Missing required TIFF sample metadata");
        if(!w||!h||w>limits.dimension||h>limits.dimension||!channels||channels>8||
            (photo!=PHOTOMETRIC_MINISWHITE&&photo!=PHOTOMETRIC_MINISBLACK&&photo!=PHOTOMETRIC_RGB)||
            (photo==PHOTOMETRIC_RGB&&channels<3)||orientation<1||orientation>8||
            (planar!=PLANARCONFIG_CONTIG&&planar!=PLANARCONFIG_SEPARATE)||
            !allowed_codec(compression)||!TIFFIsCODECConfigured(compression)||
            ((format==SAMPLEFORMAT_UINT||format==SAMPLEFORMAT_INT)?(bits!=8&&bits!=16&&bits!=32):
              (format!=SAMPLEFORMAT_IEEEFP||(bits!=16&&bits!=32&&bits!=64))))
            throw std::runtime_error("Unsupported native compressed TIFF sample layout");
        // libtiff delivers host-endian original samples, including predictor reversal.
        Page page{page_index,w,h,channels,bits,format,photo,orientation,true,{},0};
        std::uint16_t extra_count=0;std::uint16_t* extras=nullptr;
        if(TIFFGetField(t,TIFFTAG_EXTRASAMPLES,&extra_count,&extras)){
            if(extra_count>channels-(photo==PHOTOMETRIC_RGB?3u:1u)||(!extras&&extra_count))
                throw std::runtime_error("Invalid TIFF extra samples");
            page.extra_count=extra_count;
            for(unsigned i=0;i<extra_count;++i){
                if(extras[i]>2)throw std::runtime_error("Unsupported TIFF extra sample type");
                page.extra[i]=extras[i];
            }
        }
        const auto pixels=multiply(w,h);
        if(work>limits.total_pixels||pixels>limits.total_pixels-work)
            throw std::runtime_error("Compressed TIFF pixel budget");
        work+=pixels;
        const bool tiled=TIFFIsTiled(t)!=0,separate=planar==PLANARCONFIG_SEPARATE;
        const unsigned planes=separate?channels:1u;
        const auto bytes_per_sample=static_cast<unsigned>(bits)/8;
        const auto plane_pixel=bytes_per_sample*(separate?1u:channels);
        const auto pixel_bytes=bytes_per_sample*channels;
        std::uint32_t bw=w,bh=0;
        if(tiled){
            if(!TIFFGetField(t,TIFFTAG_TILEWIDTH,&bw)||!TIFFGetField(t,TIFFTAG_TILELENGTH,&bh))
                throw std::runtime_error("Missing TIFF tile dimensions");
        }else if(!TIFFGetFieldDefaulted(t,TIFFTAG_ROWSPERSTRIP,&bh))
            throw std::runtime_error("Missing TIFF strip height");
        if(!tiled)bh=std::min(bh,h);
        if(!bw||!bh||bw>limits.dimension||bh>limits.dimension)
            throw std::runtime_error("TIFF block geometry");
        const auto across=(static_cast<std::uint64_t>(w)+bw-1)/bw;
        const auto down=(static_cast<std::uint64_t>(h)+bh-1)/bh;
        const auto count=multiply(multiply(across,down),planes);
        if(count>limits.blocks-blocks||count!=(tiled?TIFFNumberOfTiles(t):TIFFNumberOfStrips(t)))
            throw std::runtime_error("TIFF block count mismatch");
        blocks+=count;
        // Decode each block once, retaining only one spatial region across all planes.
        const auto stride=multiply(bw,plane_pixel);
        if((tiled?TIFFTileRowSize64(t):TIFFScanlineSize64(t))!=stride)
            throw std::runtime_error("TIFF native row stride mismatch");
        for(std::uint64_t iy=0;iy<down;++iy)for(std::uint64_t ix=0;ix<across;++ix){
            const auto x=static_cast<std::uint32_t>(ix*bw),y=static_cast<std::uint32_t>(iy*bh);
            const auto vw=std::min(bw,w-x),vh=std::min(bh,h-y);
            const auto stored_h=tiled?bh:vh;
            const auto extent=multiply(stride,stored_h);
            if(!extent||multiply(extent,planes)>block_limit||
                extent>static_cast<std::uint64_t>(std::numeric_limits<tmsize_t>::max()))
                throw std::runtime_error("Compressed TIFF decoded block exceeds memory policy");
            std::vector<std::vector<std::byte>> decoded(planes);
            for(unsigned p=0;p<planes;++p){
                const auto id=tiled?TIFFComputeTile(t,x,y,0,static_cast<std::uint16_t>(p)):
                    TIFFComputeStrip(t,y,static_cast<std::uint16_t>(p));
                if(id>=count)throw std::runtime_error("TIFF plane index mismatch");
                validate_raw_extent(t,id,length);
                auto& b=decoded[p];b.resize(static_cast<std::size_t>(extent));
                const auto expected=static_cast<tmsize_t>(extent);
                const auto got=tiled?TIFFReadEncodedTile(t,id,b.data(),expected):
                    TIFFReadEncodedStrip(t,id,b.data(),expected);
                if(got!=expected||source.failed)throw std::runtime_error("Incomplete native TIFF block decode");
            }
            const auto output_row=multiply(vw,pixel_bytes);
            if(output_row>limits.chunk_bytes)throw std::runtime_error("TIFF row exceeds IPC policy");
            const auto rows=static_cast<std::uint32_t>(std::min<std::uint64_t>(vh,limits.chunk_bytes/output_row));
            std::vector<std::byte> out(static_cast<std::size_t>(rows*output_row));
            for(std::uint32_t row=0;row<vh;){
                const auto take=std::min(rows,vh-row);
                for(std::uint32_t j=0;j<take;++j){
                    const auto src=static_cast<std::size_t>((row+j)*stride);
                    const auto dst=static_cast<std::size_t>(j*output_row);
                    if(!separate)std::memcpy(out.data()+dst,decoded[0].data()+src,static_cast<std::size_t>(output_row));
                    else for(std::uint32_t col=0;col<vw;++col)for(unsigned p=0;p<planes;++p){
                        std::memcpy(out.data()+dst+static_cast<std::size_t>(col)*pixel_bytes+p*bytes_per_sample,
                            decoded[p].data()+src+static_cast<std::size_t>(col)*bytes_per_sample,bytes_per_sample);
                    }
                }
                sink(page,Region{x,y+row,vw,take},
                    std::span<const std::byte>(out).first(static_cast<std::size_t>(take*output_row)));
                row+=take;
            }
        }
        ++page_index;
        if(TIFFLastDirectory(t))break;
        if(!TIFFReadDirectory(t)||source.failed)throw std::runtime_error("Incomplete TIFF directory chain");
    }while(true);
    if(source.failed||!page_index)throw std::runtime_error("Compressed TIFF failed");
    return page_index;
}
}
