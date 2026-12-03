#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace media::precision {
// Native binary64 samples, with explicit byte order. No float32 intermediate.
inline std::vector<double> decode_binary64(std::span<const std::byte> bytes,bool little_endian,
    std::size_t max_samples=4u*1024u*1024u){
    static_assert(sizeof(double)==8&&std::numeric_limits<double>::is_iec559);
    if(bytes.empty()||bytes.size()%8||bytes.size()/8>max_samples)
        throw std::invalid_argument("Invalid Float64 sample extent");
    std::vector<double> result;
    result.reserve(bytes.size()/8);
    for(std::size_t at=0;at<bytes.size();at+=8){
        std::uint64_t bits=0;
        for(unsigned i=0;i<8;++i){
            const auto index=little_endian?i:7-i;
            bits|=std::to_integer<std::uint64_t>(bytes[at+index])<<(8*i);
        }
        const auto sample=std::bit_cast<double>(bits);
        if(!std::isfinite(sample))throw std::invalid_argument("Nonfinite Float64 sample");
        result.push_back(sample);
    }
    return result;
}
struct Float64Quality {
    double min{},max{},mean{},variance{};
    double normalized_mean{},normalized_variance{},edge_energy{},laplacian_energy{};
    double haar_noise_mad{};
    std::uint64_t pixels{},edge_samples{},laplacian_samples{},noise_samples{};
};

namespace detail {
struct Moments {
    double mean{},m2{};
    std::uint64_t n{};
    void add(double x){
        ++n;
        const auto delta=x-mean;
        mean+=delta/static_cast<double>(n);
        m2+=delta*(x-mean);
        if(!std::isfinite(mean)||!std::isfinite(m2))
            throw std::runtime_error("Float64 moments exceed finite numeric range");
    }
    double variance()const{return n?std::max(0.,m2/static_cast<double>(n)):0.;}
};
inline double median(std::vector<double>& v){
    if(v.empty())return 0.;
    const auto mid=v.begin()+static_cast<std::ptrdiff_t>(v.size()/2);
    std::nth_element(v.begin(),mid,v.end());
    if(v.size()%2)return *mid;
    const auto low=*std::max_element(v.begin(),mid);
    return low/2.+*mid/2.;
}
}

// The reference range is an explicit physical/sample-domain policy.
// Values outside it are rejected instead of silently clipping scientific
// data. Noise uses the unquantized binary64 Haar-coefficient median.
inline Float64Quality analyze_float64(std::span<const double> samples,
    std::uint32_t width,std::uint32_t height,double black,double white,
    std::size_t max_pixels=4u*1024u*1024u){
    const auto n=static_cast<std::uint64_t>(width)*height;
    const auto span=white-black;
    if(!width||!height||n!=samples.size()||n>max_pixels||
       !std::isfinite(black)||!std::isfinite(white)||!std::isfinite(span)||span<=0)
        throw std::invalid_argument("Invalid Float64 quality domain");
    Float64Quality result;
    result.pixels=n;
    result.min=std::numeric_limits<double>::infinity();
    result.max=-result.min;
    detail::Moments raw,normalized;
    for(auto value:samples){
        if(!std::isfinite(value)||value<black||value>white)
            throw std::invalid_argument("Float64 sample outside declared reference range");
        raw.add(value);
        normalized.add((value-black)/span);
        result.min=std::min(result.min,value);
        result.max=std::max(result.max,value);
    }
    result.mean=raw.mean;result.variance=raw.variance();
    result.normalized_mean=normalized.mean;result.normalized_variance=normalized.variance();
    const auto at=[&](std::uint32_t x,std::uint32_t y){
        return (samples[static_cast<std::size_t>(y)*width+x]-black)/span;
    };
    std::vector<double> noise;
    noise.reserve(static_cast<std::size_t>(n));
    double edge_sum=0,lap_sum=0;
    for(std::uint32_t y=0;y<height;++y)for(std::uint32_t x=0;x<width;++x){
        const auto c=at(x,y);
        if(x){const auto d=c-at(x-1,y);edge_sum+=d*d;++result.edge_samples;}
        if(y){const auto d=c-at(x,y-1);edge_sum+=d*d;++result.edge_samples;}
        if(x&&y&&x+1<width&&y+1<height){
            const auto lap=4*c-at(x-1,y)-at(x+1,y)-at(x,y-1)-at(x,y+1);
            lap_sum+=lap*lap;++result.laplacian_samples;
        }
        if(x+1<width&&y+1<height){
            const auto r=at(x+1,y),d=at(x,y+1),e=at(x+1,y+1);
            if(std::abs(c+d-r-e)<.12&&std::abs(c+r-d-e)<.12)
                noise.push_back(std::abs(c-r-d+e)/2.);
        }
    }
    if(result.edge_samples)result.edge_energy=edge_sum/static_cast<double>(result.edge_samples);
    if(result.laplacian_samples)result.laplacian_energy=lap_sum/static_cast<double>(result.laplacian_samples);
    result.noise_samples=noise.size();
    result.haar_noise_mad=detail::median(noise)/.6744897501960817;
    return result;
}
} // namespace media::precision
