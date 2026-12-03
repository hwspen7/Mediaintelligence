#include "camera_color.hpp"
#include <libraw/libraw.h>
#include <cstring>
#include <memory>
#include <string>
namespace media_worker {
namespace {
void check_raw(int code,const char* action){
    if(code!=LIBRAW_SUCCESS)throw std::runtime_error(std::string(action)+": "+libraw_strerror(code));
}
struct FreeImage{void operator()(libraw_processed_image_t* image)const{if(image)LibRaw::dcraw_clear_mem(image);}};
}
media::PrecisionImage decode_camera_color(std::span<const std::byte> input,unsigned index){
    if(input.empty()||input.size()>media::precision_full_plane_source_limit)throw std::invalid_argument("Invalid camera color source");
    LibRaw raw;
    raw.imgdata.rawparams.max_raw_memory_mb=512;
    raw.imgdata.rawparams.use_rawspeed=0;raw.imgdata.rawparams.use_dngsdk=0;
    raw.imgdata.rawparams.shot_select=index;
    check_raw(raw.open_buffer(input.data(),input.size()),"Open camera color source");
    const auto frames=raw.imgdata.idata.raw_count;
    if(!frames||frames>1024||index>=frames)throw std::invalid_argument("Camera shot unavailable");
    const auto& sizes=raw.imgdata.sizes;
    if(!sizes.raw_width||!sizes.raw_height||static_cast<std::uint64_t>(sizes.raw_width)*sizes.raw_height>24ull*1024*1024)
        throw std::runtime_error("Camera color rendering exceeds full-plane budget");
    const auto& color=raw.imgdata.color;
    // Reject absent camera white balance or matrix instead of assuming sRGB.
    for(unsigned c=0;c<3;++c)if(!std::isfinite(color.cam_mul[c])||color.cam_mul[c]<=0)
        throw std::runtime_error("Camera white balance unavailable");
    for(unsigned c=0;c<3;++c){
        double total=0;
        for(unsigned k=0;k<3;++k){
            const auto value=color.rgb_cam[c][k];
            if(!std::isfinite(value))throw std::runtime_error("Invalid camera color matrix");
            total+=std::abs(value);
        }
        if(total==0.)throw std::runtime_error("Camera color matrix unavailable");
    }
    auto& params=raw.imgdata.params;
    params.output_color=1;params.output_bps=16;
    params.gamm[0]=1.;params.gamm[1]=1.;
    params.use_camera_wb=1;params.use_auto_wb=0;params.use_camera_matrix=1;
    params.no_auto_bright=1;params.adjust_maximum_thr=0.f;params.user_qual=3;
    params.half_size=0;params.user_flip=-1;
    params.camera_profile=nullptr;params.output_profile=nullptr;params.bad_pixels=nullptr;params.dark_frame=nullptr;
    check_raw(raw.unpack(),"Unpack camera color source");
    if(raw.error_count()!=0)throw std::runtime_error("Damaged camera color source");
    check_raw(raw.dcraw_process(),"Develop camera matrix and white balance");
    int status{};
    std::unique_ptr<libraw_processed_image_t,FreeImage> image(raw.dcraw_make_mem_image(&status));
    check_raw(status,"Read linear camera render");
    if(!image||image->type!=LIBRAW_IMAGE_BITMAP||image->colors!=3||image->bits!=16||!image->width||!image->height||
       static_cast<std::uint64_t>(image->width)*image->height*6!=image->data_size)
        throw std::runtime_error("Invalid linear camera rendering");
    media::PrecisionImage result{image->width,image->height,3,32,index,frames,media::PixelDomain::camera_linear_render,0,0,0,{}};
    std::array<media::SampleAccumulator,3> stats;media::LightAccumulator light;
    const auto count=static_cast<std::size_t>(image->width)*image->height;
    for(std::size_t p=0;p<count;++p){
        std::array<double,3> values{};
        for(unsigned c=0;c<3;++c){
            std::uint16_t code{};std::memcpy(&code,image->data+(p*3+c)*2,2);
            values[c]=code/65535.;stats[c].append(values[c]);
        }
        light.append(media::rec709_luminance[0]*values[0]+media::rec709_luminance[1]*values[1]+media::rec709_luminance[2]*values[2]);
    }
    for(unsigned c=0;c<3;++c)result.channel[c]=stats[c].finish();
    result.light=light.finish(media::LightBasis::camera_linear_srgb);return result;
}
}
