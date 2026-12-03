#pragma once
#include "professional_media/exr_blocks.hpp"
#include "professional_media/typed_rgb_projection.hpp"
#include <cstring>

namespace media {
// A display projection for a single flat EXR part, using its base level.
// All native chunks (including non-display channels and reduced levels) must
// still pass the independent worker coverage validation before publication.
class ExrRgbProjection {
    struct Tile {unsigned x{},y{},w{},h{};std::vector<std::byte> rgb;std::vector<double> precise;};
    std::vector<Tile> tiles_;
    native_exr::Chunk current_{};
    std::array<std::vector<double>,5> values_;
    unsigned nominal_w_{},nominal_h_{},width_{},height_{};
    std::int32_t origin_x_{},origin_y_{};
    std::uint64_t pixels_{};
    bool active_{},projectable_{true},retain_precision_{};
    static constexpr std::uint64_t pixel_limit=32ull*1024*1024;
    static unsigned channel(std::string_view name){
        if(name=="R")return 0;
        if(name=="G")return 1;
        if(name=="B")return 2;
        if(name=="Y")return 3;
        if(name=="A")return 4;
        return 5;
    }
    void flush(){
        if(!active_)return;
        const auto& c=current_;
        const auto n=static_cast<std::size_t>(c.width)*c.height;
        const bool rgb=values_[0].size()==n&&values_[1].size()==n&&values_[2].size()==n;
        const bool gray=values_[3].size()==n&&values_[0].empty()&&values_[1].empty()&&values_[2].empty();
        if(!rgb&&!gray)throw std::runtime_error("EXR has no unambiguous RGB or Y display channels");
        unsigned x{},y{};
        if(tiles_.empty()){
            nominal_w_=c.width;nominal_h_=c.height;origin_x_=c.x;origin_y_=c.y;
        }
        if(c.storage==0){
            const auto yy=static_cast<std::int64_t>(c.y)-origin_y_;
            if(c.x!=origin_x_||c.width!=nominal_w_||yy<0||yy>rgb_analysis_dimension||
                static_cast<std::uint64_t>(yy)!=height_)
                throw std::runtime_error("EXR scanline placement");
            y=static_cast<unsigned>(yy);
        }else{
            const auto xx=static_cast<std::int64_t>(c.x)*nominal_w_;
            const auto yy=static_cast<std::int64_t>(c.y)*nominal_h_;
            if(xx<0||yy<0||xx>rgb_analysis_dimension||yy>rgb_analysis_dimension||
                c.width>nominal_w_||c.height>nominal_h_)
                throw std::runtime_error("EXR tile placement");
            x=static_cast<unsigned>(xx);y=static_cast<unsigned>(yy);
        }
        if(n>pixel_limit-pixels_||tiles_.size()>=native_exr::chunk_limit)
            throw std::runtime_error("EXR review raster budget");
        Tile tile{x,y,c.width,c.height,std::vector<std::byte>(n*3),{}};
        if(retain_precision_)tile.precise.resize(n*3);
        const auto matrix=c.has_chromaticities?color::chromaticities_to_bt709(c.chromaticities):color::Matrix{{{1,0,0},{0,1,0},{0,0,1}}};
        for(std::size_t i=0;i<n;++i){
            const auto a=values_[4].empty()?1.:values_[4][i];
            if(!std::isfinite(a)||a<0||a>1)throw std::runtime_error("EXR alpha outside review range");
            std::array<double,3> color{};
            for(unsigned k=0;k<3;++k){
                const auto v=values_[gray?3u:k][i];
                if(!std::isfinite(v))throw std::runtime_error("Nonfinite EXR display channel");
                // OpenEXR's conventional RGBA is associated alpha.
                color[k]=a>0?v/a:0.;
            }
            if(rgb&&c.has_chromaticities)color=media::color::multiply(matrix,color);
            color=project_linear_review(color);
            for(unsigned k=0;k<3;++k){
                const auto v=media::color::composite_srgb(std::clamp(color[k],0.,1.),a);
                tile.rgb[i*3+k]=review_quantize(v);
                if(retain_precision_)tile.precise[i*3+k]=v;
            }
        }
        width_=std::max(width_,x+c.width);height_=std::max(height_,y+c.height);
        pixels_+=n;tiles_.push_back(std::move(tile));
        for(auto& v:values_)v.clear();
        active_=false;
    }
public:
    explicit ExrRgbProjection(bool retain_precision=false):retain_precision_(retain_precision){}
    void accept(const native_exr::Block& b){
        const auto& c=b.chunk;
        if(c.part||c.deep()){projectable_=false;return;}
        if(c.level_x||c.level_y){flush();return;}
        if(!projectable_)return;
        if(!active_||current_!=c){flush();current_=c;active_=true;}
        const auto k=channel(b.name);
        if(k==5)return;
        const auto n=static_cast<std::size_t>(c.width)*c.height;
        if(n>1048576||b.x_sampling!=1||b.y_sampling!=1||b.samples!=n||!values_[k].empty())
            throw std::runtime_error("Unsupported EXR display channel sampling");
        native_tiff::Page type{};
        type.bits=b.type==1?16u:32u;type.sample_format=b.type==0?1u:3u;type.little_endian=true;
        const auto stride=native_exr::bytes_per_sample(b.type);
        values_[k].resize(n);
        for(std::size_t i=0;i<n;++i)values_[k][i]=native_tiff::sample_value(b.data.subspan(i*stride,stride),type);
    }
    DecodedImage finish(const native_exr::Summary& summary,std::vector<double>* precise=nullptr){
        if(precise&&!retain_precision_)throw std::invalid_argument("EXR precision was not retained");
        if(!projectable_||summary.parts!=1)
            throw std::runtime_error("Multipart or deep EXR requires structured native analysis, not a single RGB projection");
        flush();
        if(!valid_analysis_geometry(width_,height_)||pixels_!=static_cast<std::uint64_t>(width_)*height_)
            throw std::runtime_error("Incomplete EXR review raster");
        DecodedImage out{{width_,height_,static_cast<std::size_t>(pixels_)*3},std::vector<std::byte>(static_cast<std::size_t>(pixels_)*3)};
        if(precise)precise->resize(static_cast<std::size_t>(pixels_)*3);
        // Require contiguous row bands and no overlapping or missing tiles.
        unsigned band_y=0,band_x=0,band_h=0;
        for(const auto& t:tiles_){
            if(t.y!=band_y||t.x!=band_x||t.w>width_-band_x||t.h>height_-band_y||
                (band_x&&t.h!=band_h))throw std::runtime_error("EXR review tile coverage");
            if(!band_x)band_h=t.h;
            for(unsigned y=0;y<t.h;++y){
                const auto dst=(static_cast<std::size_t>(t.y+y)*width_+t.x)*3;
                const auto src=static_cast<std::size_t>(y)*t.w*3;
                std::memcpy(out.rgb.data()+dst,t.rgb.data()+src,static_cast<std::size_t>(t.w)*3);
                if(precise)std::copy_n(t.precise.data()+src,static_cast<std::size_t>(t.w)*3,precise->data()+dst);
            }
            band_x+=t.w;
            if(band_x==width_){band_x=0;band_y+=band_h;}
        }
        if(band_x||band_y!=height_)throw std::runtime_error("EXR review coverage");
        return out;
    }
};
}
