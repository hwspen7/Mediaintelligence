#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <OpenEXR/ImfDeepFrameBuffer.h>
#include <OpenEXR/ImfMultiPartOutputFile.h>
#include <OpenEXR/ImfOutputPart.h>
#include <OpenEXR/ImfTiledOutputPart.h>
#include <OpenEXR/ImfDeepScanLineOutputPart.h>
#include <OpenEXR/ImfDeepTiledOutputPart.h>
#include <OpenEXR/ImfPartType.h>
#include <OpenEXR/ImfStringAttribute.h>
#include <Imath/half.h>
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace exr=OPENEXR_IMF_NAMESPACE;
namespace imath=IMATH_NAMESPACE;
namespace {
exr::Header header(const char* name,const std::string& type){
    exr::Header h(4,4);h.setName(name);h.setType(type);
    // OpenEXRCore 3.5.5 strict reader requires the deep-file version on
    // every part when the file carries the nonimage-data flag.
    h.setVersion(1);return h;
}
void flat_channels(exr::Header& h){
    h.channels().insert("R",exr::Channel(exr::HALF));
    h.channels().insert("U",exr::Channel(exr::UINT));
    h.channels().insert("Z",exr::Channel(exr::FLOAT));
}
struct Flat {
    std::vector<imath::half> r;
    std::vector<std::uint32_t> u;
    std::vector<float> z;
    exr::FrameBuffer buffer;
    Flat(unsigned w,unsigned h,float value):r(static_cast<std::size_t>(w)*h,imath::half(value)),
        u(r.size(),0xf0000001u),z(r.size(),-value){
        buffer.insert("R",exr::Slice(exr::HALF,reinterpret_cast<char*>(r.data()),sizeof(imath::half),w*sizeof(imath::half)));
        buffer.insert("U",exr::Slice(exr::UINT,reinterpret_cast<char*>(u.data()),sizeof(std::uint32_t),w*sizeof(std::uint32_t)));
        buffer.insert("Z",exr::Slice(exr::FLOAT,reinterpret_cast<char*>(z.data()),sizeof(float),w*sizeof(float)));
    }
};
struct Deep {
    std::array<std::uint32_t,16> counts{};
    std::array<std::array<float,2>,16> z{};
    std::array<std::array<imath::half,2>,16> a{};
    std::array<float*,16> zp{};
    std::array<imath::half*,16> ap{};
    exr::DeepFrameBuffer buffer;
    Deep(){
        for(std::size_t i=0;i<counts.size();++i){
            counts[i]=i%2?2u:0u;
            z[i]={1.25f,4.5f};a[i]={imath::half(.25f),imath::half(.75f)};
            zp[i]=z[i].data();ap[i]=a[i].data();
        }
        buffer.insertSampleCountSlice(exr::Slice(exr::UINT,reinterpret_cast<char*>(counts.data()),4,16));
        buffer.insert("A",exr::DeepSlice(exr::HALF,reinterpret_cast<char*>(ap.data()),sizeof(imath::half*),4*sizeof(imath::half*),sizeof(imath::half)));
        buffer.insert("Z",exr::DeepSlice(exr::FLOAT,reinterpret_cast<char*>(zp.data()),sizeof(float*),4*sizeof(float*),sizeof(float)));
    }
};
void visual_fixture(const char* path,const char* note){
    std::array<exr::Header,2> h{header("rgb",exr::SCANLINEIMAGE),header("deep_rgba",exr::DEEPSCANLINE)};
    for(auto& part:h)for(const auto* name:{"R","G","B"})part.channels().insert(name,exr::Channel(exr::FLOAT));
    h[0].compression()=exr::ZIP_COMPRESSION;
    h[1].compression()=exr::ZIPS_COMPRESSION;
    h[1].channels().insert("A",exr::Channel(exr::FLOAT));
    h[1].channels().insert("Z",exr::Channel(exr::FLOAT));
    h[0].insert("comments",exr::StringAttribute(note));
    h[1].insert("comments",exr::StringAttribute(note));
    exr::MultiPartOutputFile out(path,h.data(),static_cast<int>(h.size()),false,1);
    {
        std::array<float,16> red{},green{},blue{};
        red.fill(1.f);green.fill(.5f);
        exr::FrameBuffer b;
        b.insert("R",exr::Slice(exr::FLOAT,reinterpret_cast<char*>(red.data()),4,16));
        b.insert("G",exr::Slice(exr::FLOAT,reinterpret_cast<char*>(green.data()),4,16));
        b.insert("B",exr::Slice(exr::FLOAT,reinterpret_cast<char*>(blue.data()),4,16));
        exr::OutputPart p(out,0);p.setFrameBuffer(b);p.writePixels(4);
    }
    {
        // Front sample red=.5, back sample green=.5, both associated
        // alpha=.5. Store in reverse depth order to exercise sorting.
        std::array<std::uint32_t,16> count{};count.fill(2);
        std::array<std::array<std::array<float,2>,16>,5> value{};
        std::array<std::array<float*,16>,5> ptr{};
        constexpr std::array<const char*,5> names{"R","G","B","A","Z"};
        for(unsigned i=0;i<16;++i){
            value[0][i]={0.f,.5f};value[1][i]={.5f,0.f};value[2][i]={0.f,0.f};
            value[3][i]={.5f,.5f};value[4][i]={2.f,1.f};
            for(unsigned c=0;c<5;++c)ptr[c][i]=value[c][i].data();
        }
        exr::DeepFrameBuffer b;
        b.insertSampleCountSlice(exr::Slice(exr::UINT,reinterpret_cast<char*>(count.data()),4,16));
        for(unsigned c=0;c<5;++c)b.insert(names[c],exr::DeepSlice(exr::FLOAT,
            reinterpret_cast<char*>(ptr[c].data()),sizeof(float*),4*sizeof(float*),sizeof(float)));
        exr::DeepScanLineOutputPart p(out,1);p.setFrameBuffer(b);p.writePixels(4);
    }
}
}
int main(int argc,char** argv){
    try{
        if(argc==4&&std::string_view(argv[2])=="--visual"){visual_fixture(argv[1],argv[3]);return 0;}
        if(argc!=2)throw std::runtime_error("Fixture output path required");
        std::array<exr::Header,5> h{header("flat",exr::SCANLINEIMAGE),header("mip",exr::TILEDIMAGE),
            header("rip",exr::TILEDIMAGE),header("deep_scan",exr::DEEPSCANLINE),header("deep_tile",exr::DEEPTILE)};
        for(unsigned i=0;i<3;++i){flat_channels(h[i]);h[i].compression()=exr::ZIP_COMPRESSION;}
        h[1].setTileDescription(exr::TileDescription(2,2,exr::MIPMAP_LEVELS));
        h[2].setTileDescription(exr::TileDescription(2,2,exr::RIPMAP_LEVELS));
        for(unsigned i=3;i<5;++i){
            h[i].compression()=exr::ZIPS_COMPRESSION;
            h[i].channels().insert("A",exr::Channel(exr::HALF));
            h[i].channels().insert("Z",exr::Channel(exr::FLOAT));
        }
        h[4].setTileDescription(exr::TileDescription(2,2,exr::ONE_LEVEL));
        exr::MultiPartOutputFile out(argv[1],h.data(),static_cast<int>(h.size()),false,1);
        {exr::OutputPart part(out,0);Flat data(4,4,2.f);part.setFrameBuffer(data.buffer);part.writePixels(4);}
        for(int p=1;p<=2;++p){
            exr::TiledOutputPart part(out,p);
            for(int ly=0;ly<part.numYLevels();++ly)for(int lx=0;lx<part.numXLevels();++lx){
                if(!part.isValidLevel(lx,ly))continue;
                Flat data(static_cast<unsigned>(part.levelWidth(lx)),static_cast<unsigned>(part.levelHeight(ly)),
                    static_cast<float>(2+lx+ly*4));
                part.setFrameBuffer(data.buffer);
                part.writeTiles(0,part.numXTiles(lx)-1,0,part.numYTiles(ly)-1,lx,ly);
            }
        }
        {exr::DeepScanLineOutputPart part(out,3);Deep data;part.setFrameBuffer(data.buffer);part.writePixels(4);}
        {exr::DeepTiledOutputPart part(out,4);Deep data;part.setFrameBuffer(data.buffer);part.writeTiles(0,1,0,1,0,0);}
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
