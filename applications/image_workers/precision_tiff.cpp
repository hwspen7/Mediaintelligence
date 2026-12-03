#include "precision_tiff.hpp"
#include <tiffio.h>
#include <cstring>
#include <cstdio>
#include <memory>
#include <string_view>
namespace {
struct Memory{
    std::span<const std::byte> input;
    std::size_t cursor{};
    static tmsize_t read(thandle_t opaque,void* target,tmsize_t size){
        auto& self=*static_cast<Memory*>(opaque);
        if(size<0)return -1;
        const auto n=std::min(static_cast<std::size_t>(size),self.input.size()-self.cursor);
        if(n)std::memcpy(target,self.input.data()+self.cursor,n);
        self.cursor+=n;return static_cast<tmsize_t>(n);
    }
    static tmsize_t write(thandle_t,void*,tmsize_t){return -1;}
    static toff_t seek(thandle_t opaque,toff_t offset,int origin){
        auto& self=*static_cast<Memory*>(opaque);
        const auto end=static_cast<std::int64_t>(self.input.size());
        const auto base=origin==SEEK_SET?0ll:origin==SEEK_CUR?static_cast<std::int64_t>(self.cursor):origin==SEEK_END?end:-1ll;
        const auto delta=std::bit_cast<std::int64_t>(static_cast<std::uint64_t>(offset));
        if(base<0||delta< -base||delta>end-base)return static_cast<toff_t>(-1);
        self.cursor=static_cast<std::size_t>(base+delta);return static_cast<toff_t>(self.cursor);
    }
    static int close(thandle_t){return 0;}
    static toff_t size(thandle_t opaque){return static_cast<toff_t>(static_cast<Memory*>(opaque)->input.size());}
    static int map(thandle_t,void**,toff_t*){return 0;}
    static void unmap(thandle_t,void*,toff_t){}
};
struct Options{TIFFOpenOptions* value=TIFFOpenOptionsAlloc();~Options(){TIFFOpenOptionsFree(value);}};
struct Close{void operator()(TIFF* t)const noexcept{if(t)TIFFClose(t);}};
constexpr std::uint64_t block_limit=16ull*1024*1024;
template<class T>double sample(const std::byte* address){
    T value{};std::memcpy(&value,address,sizeof(value));return static_cast<double>(value);
}
double read_sample(const std::byte* address,unsigned bits,unsigned format){
    if(format==SAMPLEFORMAT_IEEEFP)return sample<float>(address);
    if(format==SAMPLEFORMAT_INT){
        if(bits==8)return sample<std::int8_t>(address);
        if(bits==16)return sample<std::int16_t>(address);
        return sample<std::int32_t>(address);
    }
    if(bits==8)return sample<std::uint8_t>(address);
    if(bits==16)return sample<std::uint16_t>(address);
    return sample<std::uint32_t>(address);
}
}
bool is_precision_tiff(std::span<const std::byte> input){
    if(input.size()<4)return false;
    const std::string_view x(reinterpret_cast<const char*>(input.data()),4);
    // RAW/CFA BigTIFF directories are screened by the shared classifier.
    return x==std::string_view("II\x2a\0",4)||x==std::string_view("MM\0\x2a",4)||
        x==std::string_view("II\x2b\0",4)||x==std::string_view("MM\0\x2b",4);
}
media::PrecisionImage decode_precision_tiff(std::span<const std::byte> input,unsigned frame){
    if(!is_precision_tiff(input)||input.size()>media::precision_source_limit)throw std::invalid_argument("Invalid precise TIFF source");
    Memory memory{input};Options options;
    if(!options.value)throw std::bad_alloc();
    TIFFOpenOptionsSetMaxSingleMemAlloc(options.value,64*1024*1024);
    TIFFOpenOptionsSetMaxCumulatedMemAlloc(options.value,256*1024*1024);
    const std::unique_ptr<TIFF,Close> t(TIFFClientOpenExt("bounded-image","rm",&memory,
        Memory::read,Memory::write,Memory::seek,Memory::close,Memory::size,Memory::map,Memory::unmap,options.value));
    if(!t)throw std::runtime_error("Open static TIFF decoder failed");
    unsigned frames=1;
    while(!TIFFLastDirectory(t.get())){
        if(frames>=1024||!TIFFReadDirectory(t.get()))throw std::runtime_error("Invalid or excessive TIFF directory chain");
        ++frames;
    }
    if(frame>=frames||!TIFFSetDirectory(t.get(),static_cast<tdir_t>(frame)))throw std::invalid_argument("TIFF frame unavailable");
    std::uint32_t w{},h{};
    std::uint16_t bits{},channels{},format{},planar{},photometric{};
    if(!TIFFGetField(t.get(),TIFFTAG_IMAGEWIDTH,&w)||!TIFFGetField(t.get(),TIFFTAG_IMAGELENGTH,&h)||
       !TIFFGetFieldDefaulted(t.get(),TIFFTAG_BITSPERSAMPLE,&bits)||!TIFFGetFieldDefaulted(t.get(),TIFFTAG_SAMPLESPERPIXEL,&channels)||
       !TIFFGetFieldDefaulted(t.get(),TIFFTAG_SAMPLEFORMAT,&format)||!TIFFGetFieldDefaulted(t.get(),TIFFTAG_PLANARCONFIG,&planar)||
       !TIFFGetField(t.get(),TIFFTAG_PHOTOMETRIC,&photometric))
        throw std::runtime_error("Missing TIFF sample metadata");
    const auto pixels=static_cast<std::uint64_t>(w)*h;
    if(!pixels||pixels>media::precision_pixel_limit||w>65536||h>65536||!channels||channels>4||
       (planar!=PLANARCONFIG_CONTIG&&planar!=PLANARCONFIG_SEPARATE)||
       (format!=SAMPLEFORMAT_UINT&&format!=SAMPLEFORMAT_INT&&format!=SAMPLEFORMAT_IEEEFP)||
       (format==SAMPLEFORMAT_IEEEFP?bits!=32:(bits!=8&&bits!=16&&bits!=32))||
       (photometric!=PHOTOMETRIC_MINISWHITE&&photometric!=PHOTOMETRIC_MINISBLACK&&photometric!=PHOTOMETRIC_RGB&&
        photometric!=PHOTOMETRIC_SEPARATED&&photometric!=PHOTOMETRIC_PALETTE))
        throw std::runtime_error("TIFF sample layout is not qualified");
    // Reject RAW/CFA in this route, including a misidentified secondary IFD.
    std::array<media::SampleAccumulator,4> stats;
    const unsigned sample_bytes=bits/8u;
    const unsigned interleaved=planar==PLANARCONFIG_CONTIG?channels:1u;
    const unsigned planes=planar==PLANARCONFIG_CONTIG?1u:channels;
    const auto consume=[&](const std::byte* data,unsigned count,unsigned plane){
        for(unsigned x=0;x<count;++x)for(unsigned c=0;c<interleaved;++c)
            stats[plane+c].append(read_sample(data+(static_cast<std::size_t>(x)*interleaved+c)*sample_bytes,bits,format));
    };
    if(TIFFIsTiled(t.get())){
        std::uint32_t tw{},th{};
        if(!TIFFGetField(t.get(),TIFFTAG_TILEWIDTH,&tw)||!TIFFGetField(t.get(),TIFFTAG_TILELENGTH,&th)||
            !tw||!th||tw>65536||th>65536)throw std::runtime_error("Invalid TIFF tile geometry");
        const auto stride=static_cast<std::uint64_t>(tw)*interleaved*sample_bytes;
        const auto bytes=TIFFTileSize64(t.get());
        if(bytes!=stride*th||!bytes||bytes>block_limit)throw std::runtime_error("TIFF tile exceeds block budget");
        std::vector<std::byte> tile(static_cast<std::size_t>(bytes));
        for(unsigned plane=0;plane<planes;++plane)
            for(std::uint32_t y=0;y<h;y+=th)for(std::uint32_t x=0;x<w;x+=tw){
                const auto got=TIFFReadTile(t.get(),tile.data(),x,y,0,static_cast<std::uint16_t>(plane));
                if(got<0||static_cast<std::uint64_t>(got)!=bytes)throw std::runtime_error("Incomplete TIFF tile");
                for(std::uint32_t row=0;row<std::min(th,h-y);++row)
                    consume(tile.data()+static_cast<std::size_t>(row*stride),std::min(tw,w-x),plane);
            }
    }else{
        const auto bytes=TIFFScanlineSize64(t.get());
        if(!bytes||bytes!=static_cast<std::uint64_t>(w)*interleaved*sample_bytes||bytes>block_limit)
            throw std::runtime_error("TIFF row exceeds block budget");
        std::vector<std::byte> row(static_cast<std::size_t>(bytes));
        for(unsigned plane=0;plane<planes;++plane)
            for(std::uint32_t y=0;y<h;++y){
                if(TIFFReadScanline(t.get(),row.data(),y,static_cast<std::uint16_t>(plane))!=1)
                    throw std::runtime_error("Incomplete TIFF scanline");
                consume(row.data(),w,plane);
            }
    }
    media::PrecisionImage result{w,h,channels,bits,frame,frames,
        format==SAMPLEFORMAT_IEEEFP?media::PixelDomain::floating_code:
        format==SAMPLEFORMAT_INT?media::PixelDomain::signed_code:media::PixelDomain::unsigned_code,0,0,0,{}};
    for(unsigned c=0;c<channels;++c)result.channel[c]=stats[c].finish();
    return result;
}
