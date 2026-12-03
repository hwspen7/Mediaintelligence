#include "precision_exr.hpp"
#include <OpenEXR/ImfIO.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfInputFile.h>
#include <OpenEXR/ImfTiledInputFile.h>
#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <OpenEXR/ImfVersion.h>
#include <OpenEXR/ImfTileDescription.h>
#include <OpenEXR/ImfChromaticitiesAttribute.h>
#include <cstring>
#include <string>
#include <vector>
namespace media_worker {
namespace {
namespace exr=OPENEXR_IMF_NAMESPACE;
namespace math=IMATH_NAMESPACE;
class Memory final:public exr::IStream{
    std::span<const std::byte> bytes_;std::uint64_t cursor_{};
public:
    explicit Memory(std::span<const std::byte> bytes):IStream("bounded-exr"),bytes_(bytes){}
    bool read(char* dst,int count)override{
        if(count<0||static_cast<std::uint64_t>(count)>bytes_.size()-cursor_)throw std::runtime_error("Truncated EXR stream");
        if(count)std::memcpy(dst,bytes_.data()+static_cast<std::size_t>(cursor_),static_cast<std::size_t>(count));
        cursor_+=static_cast<std::uint64_t>(count);return cursor_<bytes_.size();
    }
    std::uint64_t tellg()override{return cursor_;}
    void seekg(std::uint64_t position)override{
        if(position>bytes_.size())throw std::runtime_error("EXR seek exceeds source");
        cursor_=position;
    }
    std::int64_t size()override{return static_cast<std::int64_t>(bytes_.size());}
};
unsigned extent(int a,int b){
    const auto size=static_cast<std::int64_t>(b)-a+1;
    if(size<1||size>65536||a< -1000000||b>1000000)throw std::runtime_error("EXR coordinate exceeds policy");
    return static_cast<unsigned>(size);
}
struct Stats{
    media::PrecisionImage result;
    std::array<media::SampleAccumulator,4> accum;
    std::vector<std::string> names;
    media::LightAccumulator light;
    media::LightBasis basis=media::LightBasis::exr_default_rec709;
    std::array<double,3> weights=media::rec709_luminance;
    explicit Stats(const exr::Header& header){
        const auto& box=header.dataWindow();
        const auto w=extent(box.min.x,box.max.x),h=extent(box.min.y,box.max.y);
        if(static_cast<std::uint64_t>(w)*h>media::precision_pixel_limit)throw std::runtime_error("EXR pixel budget exceeded");
        const auto& channels=header.channels();
        if(channels.findChannel("R")&&channels.findChannel("G")&&channels.findChannel("B"))names={"R","G","B"};
        else if(channels.findChannel("Y"))names={"Y"};
        else throw std::runtime_error("EXR requires RGB or luminance channels");
        if(names.size()==1)basis=media::LightBasis::exr_y;
        else if(const auto* attribute=header.findTypedAttribute<exr::ChromaticitiesAttribute>("chromaticities")){
            const auto& c=attribute->value();
            weights=media::luminance_weights({c.red.x,c.red.y,c.green.x,c.green.y,c.blue.x,c.blue.y,c.white.x,c.white.y});
            basis=media::LightBasis::exr_chromaticities;
        }
        if(channels.findChannel("A"))names.emplace_back("A");
        std::size_t count=0;
        for(auto it=channels.begin();it!=channels.end();++it){
            ++count;const auto& channel=it.channel();
            if((channel.type!=exr::HALF&&channel.type!=exr::FLOAT)||channel.xSampling!=1||channel.ySampling!=1)
                throw std::runtime_error("EXR channel type or sampling is not qualified");
        }
        if(count!=names.size())throw std::runtime_error("EXR auxiliary channel layout is not qualified");
        result={w,h,static_cast<unsigned>(names.size()),32,0,1,media::PixelDomain::exr_float_code,0,0,0,{}};
    }
    template<class File>void block(File& file,const math::Box2i& box,unsigned stride,unsigned rows,auto read){
        const auto width=extent(box.min.x,box.max.x),height=extent(box.min.y,box.max.y);
        if(stride<width||rows<height||static_cast<std::uint64_t>(stride)*rows*names.size()*sizeof(float)>16ull*1024*1024)
            throw std::runtime_error("EXR block exceeds memory policy");
        std::vector<float> pixels(static_cast<std::size_t>(stride)*rows*names.size());
        exr::FrameBuffer buffer;
        for(std::size_t c=0;c<names.size();++c)
            buffer.insert(names[c],exr::Slice::Make(exr::FLOAT,pixels.data()+c,box,
                names.size()*sizeof(float),static_cast<std::size_t>(stride)*names.size()*sizeof(float)));
        file.setFrameBuffer(buffer);read();
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
            const auto* values=pixels.data()+(static_cast<std::size_t>(y)*stride+x)*names.size();
            for(std::size_t c=0;c<names.size();++c)accum[c].append(values[c]);
            const auto luminance=basis==media::LightBasis::exr_y?static_cast<double>(values[0]):
                weights[0]*values[0]+weights[1]*values[1]+weights[2]*values[2];
            light.append(luminance);
        }
    }
    media::PrecisionImage finish(){
        for(unsigned c=0;c<result.channels;++c)result.channel[c]=accum[c].finish();
        result.light=light.finish(basis);
        media::validate_precision(result);return result;
    }
};
}
bool is_exr(std::span<const std::byte> input){
    return input.size()>=4&&media::wire_read(input,0)==20000630u;
}
media::PrecisionImage decode_exr_precision(std::span<const std::byte> input,unsigned index){
    if(!is_exr(input)||input.size()<8||input.size()>media::precision_source_limit||index)
        throw std::invalid_argument("Invalid single-part EXR precision request");
    const auto flags=media::wire_read(input,4);
    if((flags&0xffu)!=2u||(flags&~0x602u)!=0u)throw std::runtime_error("Deep, multipart or unknown EXR flags are not qualified");
    exr::Header::setMaxImageSize(65536,65536);exr::Header::setMaxTileSize(1024,1024);
    Memory memory(input);
    if(flags&0x200u){
        exr::TiledInputFile file(memory,0);
        if(!file.isComplete()||file.levelMode()!=exr::ONE_LEVEL)throw std::runtime_error("Incomplete or multiresolution EXR");
        Stats stats(file.header());
        const auto tw=file.tileXSize(),th=file.tileYSize();
        for(int y=0;y<file.numYTiles();++y)for(int x=0;x<file.numXTiles();++x)
            stats.block(file,file.dataWindowForTile(x,y),tw,th,[&]{file.readTile(x,y);});
        return stats.finish();
    }
    exr::InputFile file(memory,0);
    if(!file.isComplete())throw std::runtime_error("Incomplete scanline EXR");
    Stats stats(file.header());const auto box=file.header().dataWindow();
    const auto rows=std::max(1u,std::min(32u,static_cast<unsigned>((4u*1024u*1024u)/(stats.result.width*stats.result.channels*sizeof(float)))));
    for(int y=box.min.y;y<=box.max.y;){
        const auto end=std::min(box.max.y,y+static_cast<int>(rows)-1);
        const math::Box2i block(math::V2i(box.min.x,y),math::V2i(box.max.x,end));
        stats.block(file,block,stats.result.width,static_cast<unsigned>(end-y+1),[&]{file.readPixels(y,end);});y=end+1;
    }
    return stats.finish();
}
}
