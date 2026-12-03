#pragma once
#include "execution_runtime/binary_protocol.hpp"
#include "system_security/worker_containment.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
namespace media {
inline constexpr std::uint64_t precision_source_limit=512ull*1024*1024;
inline constexpr std::uint64_t precision_pixel_limit=100ull*1024*1024;
inline constexpr std::uint32_t precision_version=1,precision_color_flag=0x80000000u;
inline constexpr std::size_t precision_request_bytes=24,precision_response_bytes=40+4*40;
enum class PixelDomain:std::uint32_t{unsigned_code=1,floating_code=2,raw_unsigned_sensor=3,raw_float_sensor=4,signed_code=5,decoded_color_code=6,decoded_color_float=7,exr_float_code=8,linear_srgb=9};
struct SampleStatistics{
    std::uint64_t count{};
    double minimum{},maximum{},mean{},variance{};
};
class SampleAccumulator{
    std::uint64_t count_{};
    double minimum_{},maximum_{},mean_{},m2_{};
public:
    void append(double value){
        if(!std::isfinite(value)||std::abs(value)>static_cast<double>(std::numeric_limits<float>::max())||
           count_>=precision_pixel_limit)throw std::invalid_argument("Invalid precise pixel sample");
        if(!count_)minimum_=maximum_=value;
        minimum_=std::min(minimum_,value);maximum_=std::max(maximum_,value);
        ++count_;const auto delta=value-mean_;mean_+=delta/static_cast<double>(count_);
        m2_+=delta*(value-mean_);
    }
    SampleStatistics finish()const{
        return {count_,minimum_,maximum_,std::clamp(mean_,minimum_,maximum_),count_?std::max(0.,m2_/static_cast<double>(count_)):0.};
    }
};
struct PrecisionImage{
    std::uint32_t width{},height{},channels{},bits{},frame{},frames{};
    PixelDomain domain=PixelDomain::unsigned_code;
    std::uint32_t black_code{},white_code{},orientation{};
    std::array<SampleStatistics,4> channel{};
};
inline void precision_put64(std::span<std::byte> out,std::size_t at,std::uint64_t n){
    wire_write(out,at,static_cast<std::uint32_t>(n));wire_write(out,at+4,static_cast<std::uint32_t>(n>>32));
}
inline std::uint64_t precision_get64(std::span<const std::byte> in,std::size_t at){
    return wire_read(in,at)|(static_cast<std::uint64_t>(wire_read(in,at+4))<<32);
}
static_assert(sizeof(double)==8&&std::numeric_limits<double>::is_iec559);
inline void precision_put_double(std::span<std::byte> out,std::size_t at,double value){
    precision_put64(out,at,std::bit_cast<std::uint64_t>(value));
}
inline double precision_get_double(std::span<const std::byte> in,std::size_t at){
    const auto value=std::bit_cast<double>(precision_get64(in,at));
    if(!std::isfinite(value))throw std::invalid_argument("Non-finite image evidence");
    return value;
}
inline void validate_precision(const PrecisionImage& x){
    const auto pixels=static_cast<std::uint64_t>(x.width)*x.height;
    const auto domain=static_cast<std::uint32_t>(x.domain);
    const bool signed_integer=x.domain==PixelDomain::signed_code;
    const bool integral=signed_integer||x.domain==PixelDomain::unsigned_code||x.domain==PixelDomain::raw_unsigned_sensor||x.domain==PixelDomain::decoded_color_code;
    if(!pixels||pixels>precision_pixel_limit||!x.channels||x.channels>4||!x.frames||x.frames>1024||x.frame>=x.frames||
       domain<1||domain>9||(integral?(!x.bits||x.bits>32):x.bits!=32)||x.orientation>8)
        throw std::invalid_argument("Invalid precision image geometry/domain");
    const auto max=signed_integer?std::ldexp(1.,static_cast<int>(x.bits)-1)-1.:integral?std::ldexp(1.,static_cast<int>(x.bits))-1.:static_cast<double>(std::numeric_limits<float>::max());
    const auto min=signed_integer?-max-1.:integral?0.:-max;
    if((domain<=2||domain>=5)&&(x.black_code||x.white_code||(domain!=9&&x.orientation)))throw std::invalid_argument("Unexpected sensor metadata");
    if(x.white_code&&x.black_code>x.white_code)throw std::invalid_argument("Invalid sensor code metadata");
    for(unsigned i=0;i<4;++i){
        const auto& c=x.channel[i];
        if(i>=x.channels){
            if(c.count||c.minimum||c.maximum||c.mean||c.variance)throw std::invalid_argument("Unexpected image channel");
            continue;
        }
        if(c.count!=pixels||!std::isfinite(c.minimum)||!std::isfinite(c.maximum)||!std::isfinite(c.mean)||!std::isfinite(c.variance)||
            c.minimum<min||c.maximum>max||c.minimum>c.maximum||
            c.mean<c.minimum||c.mean>c.maximum||c.variance<0)
            throw std::invalid_argument("Invalid image sample evidence");
        const auto range=c.maximum-c.minimum;
        if(c.variance>range*range*.25+std::max(1.,range*range)*1e-9)
            throw std::invalid_argument("Invalid image variance");
    }
}
inline std::size_t write_precision(std::span<std::byte> out,const PrecisionImage& x){
    validate_precision(x);
    if(out.size()<precision_response_bytes)throw std::invalid_argument("Precision response too small");
    const std::array<std::uint32_t,10> fields{x.width,x.height,x.channels,x.bits,x.frame,x.frames,static_cast<std::uint32_t>(x.domain),x.black_code,x.white_code,x.orientation};
    for(std::size_t i=0;i<fields.size();++i)wire_write(out,4*i,fields[i]);
    for(std::size_t i=0;i<4;++i){
        const auto& c=x.channel[i];const auto at=40+40*i;
        precision_put64(out,at,c.count);precision_put_double(out,at+8,c.minimum);precision_put_double(out,at+16,c.maximum);
        precision_put_double(out,at+24,c.mean);precision_put_double(out,at+32,c.variance);
    }
    return precision_response_bytes;
}
inline PrecisionImage parse_precision(std::span<const std::byte> in){
    if(in.size()!=precision_response_bytes)throw std::invalid_argument("Invalid precision response extent");
    PrecisionImage x{wire_read(in,0),wire_read(in,4),wire_read(in,8),wire_read(in,12),wire_read(in,16),wire_read(in,20),
        static_cast<PixelDomain>(wire_read(in,24)),wire_read(in,28),wire_read(in,32),wire_read(in,36),{}};
    for(std::size_t i=0;i<4;++i){
        const auto at=40+40*i;
        x.channel[i]={precision_get64(in,at),precision_get_double(in,at+8),precision_get_double(in,at+16),
            precision_get_double(in,at+24),precision_get_double(in,at+32)};
    }
    validate_precision(x);return x;
}
// Read-only source handle; bounded response independent of image pixel count.
[[nodiscard]] PrecisionImage observe_image_precision(const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const std::filesystem::path& workspace,const std::filesystem::path& source,
    unsigned frame=0,WorkerLimits limits={1024ull*1024*1024,120000,WorkerIsolation::app_container},std::stop_token stop={},bool color_managed=false);
}
