#include "storage_engine/media_probe.hpp"
#include "image_processing/bmp_decode.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include "similarity_search/feature_vector.hpp"
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,std::size_t size){
    const auto bytes=std::as_bytes(std::span(data,size));
    try{static_cast<void>(media::open_frame(bytes,media::rgb_frame_kind));}catch(const std::invalid_argument&){}
    try{static_cast<void>(media::open_frame(bytes,media::bmp_request_kind));}catch(const std::invalid_argument&){}
    const auto result=media::probe_image_header(bytes);
    std::array<std::byte,4096> pixels{};
    try { static_cast<void>(media::decode_bmp_rgb(bytes,pixels)); } catch(const std::invalid_argument&) {}
    if(result.status==media::ProbeStatus::header_recognized &&
       (!result.width||!result.height||result.width>32768||result.height>32768||
        static_cast<std::uint64_t>(result.width)*result.height>100000000))std::abort();
    if(size && size%4==0 && size/4<=media::max_feature_dimensions){
        const media::FeatureKey key{std::string(64,'a'),"fuzz",size/4};
        const std::string_view payload(reinterpret_cast<const char*>(data),size);
        try{
            const auto values=media::decode_feature(key,payload);
            if(media::encode_feature(key,values)!=payload)std::abort();
            const auto score=media::cosine_similarity(values,values);
            if(!(score>=0.999999 && score<=1.0))std::abort();
        }catch(const std::invalid_argument&){}
    }
    return 0;
}
