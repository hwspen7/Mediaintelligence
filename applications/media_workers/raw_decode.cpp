#include "raw_decode.hpp"
#include <libraw/libraw.h>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
namespace media_worker {
namespace {
void check_raw(int code,const char* operation){
    if(code!=LIBRAW_SUCCESS)throw std::runtime_error(std::string("RAW ")+operation+": "+libraw_strerror(code));
}
struct ClearImage{
    void operator()(libraw_processed_image_t* image)const noexcept{if(image)LibRaw::dcraw_clear_mem(image);}
};
}
media::DecodedDimensions decode_raw_image(std::span<const std::byte> input,std::span<std::byte> output){
    if(input.empty()||input.size()>media::bmp_ipc_limit||output.empty()||output.size()>media::bmp_ipc_limit)
        throw std::invalid_argument("RAW input/output exceeds current image IPC budget");
    // The inherited shared input remains read-only. LibRaw receives an owned
    // memory buffer, never a path, thumbnail, external profile or sidecar.
    std::vector<std::byte> bytes(input.begin(),input.end());
    LibRaw raw;
    raw.imgdata.rawparams.max_raw_memory_mb=96;
    raw.imgdata.rawparams.use_rawspeed=0;
    raw.imgdata.rawparams.use_dngsdk=0;
    check_raw(raw.open_buffer(bytes.data(),bytes.size()),"open sensor data");
    const auto& sizes=raw.imgdata.sizes;
    if(raw.imgdata.idata.raw_count!=1)throw std::runtime_error("RAW multi-shot data requires a frame-aware engine");
    if(!sizes.raw_width||!sizes.raw_height||sizes.raw_width>8192||sizes.raw_height>8192||
       static_cast<std::uint64_t>(sizes.raw_width)*sizes.raw_height>16ull*1024*1024||
       !sizes.width||!sizes.height||static_cast<std::uint64_t>(sizes.width)*sizes.height*3>output.size())
        throw std::runtime_error("RAW sensor dimensions exceed current full-resolution budget");
    auto& params=raw.imgdata.params;
    params.output_bps=8;
    params.output_color=1; // sRGB rendering, not linear sensor evidence
    params.user_qual=3;
    params.use_camera_wb=1;
    params.use_auto_wb=0;
    params.no_auto_bright=1;
    params.adjust_maximum_thr=0.f;
    params.user_flip=-1; // use the camera's stored orientation for rendered output
    params.half_size=0;
    params.camera_profile=nullptr;params.output_profile=nullptr;
    params.bad_pixels=nullptr;params.dark_frame=nullptr;
    check_raw(raw.unpack(),"unpack sensor samples");
    if(raw.error_count()!=0)throw std::runtime_error("RAW sensor data contains decoding errors");
    const auto& sensor=raw.imgdata.rawdata;
    if(!sensor.raw_image&&!sensor.color3_image&&!sensor.color4_image&&
       !sensor.float_image&&!sensor.float3_image&&!sensor.float4_image)
        throw std::runtime_error("RAW decoder returned no sensor data");
    check_raw(raw.dcraw_process(),"develop sensor image");
    int status=LIBRAW_SUCCESS;
    const std::unique_ptr<libraw_processed_image_t,ClearImage> image(raw.dcraw_make_mem_image(&status));
    check_raw(status,"produce in-memory image");
    if(!image||image->type!=LIBRAW_IMAGE_BITMAP||image->colors!=3||image->bits!=8||
       !image->width||!image->height||image->width>8192||image->height>8192)
        throw std::runtime_error("RAW rendered image has unsupported geometry");
    const auto extent=static_cast<std::size_t>(image->width)*image->height*3;
    if(extent!=image->data_size||extent>output.size())
        throw std::runtime_error("RAW rendered image exceeds output budget");
    std::memcpy(output.data(),image->data,extent);
    return {image->width,image->height,extent};
}
}
