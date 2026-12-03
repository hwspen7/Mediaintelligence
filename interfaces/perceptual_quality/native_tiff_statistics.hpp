#pragma once
#include "image_processing/native_tiff_ipc.hpp"
#include <bit>
#include <cmath>

namespace media::native_tiff {
// Exact conversion of all supported integer and IEEE binary16/32/64
// representations into binary64. NaN/Inf are explicitly reported rather
// than silently replaced with zero or clipped to display range.
inline double sample_value(std::span<const std::byte> raw,const Page& p){
    const auto bits=p.bits;
    if((p.sample_format==1||p.sample_format==2)?(bits!=8&&bits!=16&&bits!=32):
        (p.sample_format!=3||(bits!=16&&bits!=32&&bits!=64)))
        throw std::invalid_argument("Invalid TIFF sample type");
    const auto value=integer(raw,0,bits/8,p.little_endian);
    if(p.sample_format==1)return static_cast<double>(value);
    if(p.sample_format==2){
        const auto sign=std::uint64_t{1}<<(bits-1);
        const auto signed_value=value&sign?static_cast<std::int64_t>(value)-static_cast<std::int64_t>(2*sign):
            static_cast<std::int64_t>(value);
        return static_cast<double>(signed_value);
    }
    if(bits==64)return std::bit_cast<double>(value);
    if(bits==32)return static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(value)));
    const auto sign=(value&0x8000u)?-1.:1.;
    const auto exponent=static_cast<int>((value>>10)&31u);
    const auto mantissa=value&1023u;
    if(exponent==31)return mantissa?std::numeric_limits<double>::quiet_NaN():
        sign*std::numeric_limits<double>::infinity();
    if(!exponent)return sign*std::ldexp(static_cast<double>(mantissa),-24);
    return sign*std::ldexp(1.+static_cast<double>(mantissa)/1024.,exponent-15);
}

struct ChannelStatistics {
    std::uint64_t finite{},nonfinite{},nan{},positive_infinity{},negative_infinity{};
    double minimum{},maximum{},mean{},variance{};
    double horizontal_mean_absolute_difference{},vertical_mean_absolute_difference{};
    std::uint64_t horizontal_pairs{},vertical_pairs{};
};
struct PageStatistics {
    Page page;
    std::uint64_t pixels{},bytes{};
    std::array<ChannelStatistics,8> channel{};
};
class StatisticsBuilder {
    struct Accum {
        ChannelStatistics stats{};
        double m2{},hmean{},vmean{};
    };
    Page page_;
    std::array<Accum,8> acc_{};
    std::vector<double> left_,above_;
    std::uint64_t pixels_{},bytes_{};
    bool finished_{};
    static void edge(double a,double b,double& mean,std::uint64_t& count){
        if(!std::isfinite(a)||!std::isfinite(b))return;
        const auto delta=std::abs(a-b);
        if(!std::isfinite(delta))throw std::runtime_error("Native TIFF edge exceeds binary64 range");
        ++count;mean+=(delta-mean)/static_cast<double>(count);
    }
public:
    explicit StatisticsBuilder(Page p):page_(p){
        if(!p.width||!p.height||p.width>Limits{}.dimension||p.height>Limits{}.dimension||
            !p.channels||p.channels>8)
            throw std::invalid_argument("Invalid TIFF statistics geometry");
        left_.resize(static_cast<std::size_t>(p.height)*p.channels);
        above_.resize(static_cast<std::size_t>(p.width)*p.channels);
    }
    void append(const BlockView& block){
        if(finished_||!same_page(page_,block.page))
            throw std::runtime_error("Native TIFF statistics page changed");
        const auto& r=block.region;
        const auto bytes_per_sample=page_.bits/8;
        if(!r.width||!r.height||r.x>=page_.width||r.y>=page_.height||
            r.width>page_.width-r.x||r.height>page_.height-r.y||!bytes_per_sample||
            block.samples.size()!=multiply(multiply(r.width,r.height),page_.channels*bytes_per_sample))
            throw std::runtime_error("Invalid native TIFF statistics block");
        const auto count=multiply(r.width,r.height);
        const auto expected=multiply(page_.width,page_.height);
        if(pixels_>expected||count>expected-pixels_)
            throw std::runtime_error("Native TIFF statistics pixel count");
        std::size_t at=0;
        for(std::uint32_t y=r.y;y<r.y+r.height;++y)
            for(std::uint32_t x=r.x;x<r.x+r.width;++x)
                for(unsigned c=0;c<page_.channels;++c){
                    const auto value=sample_value(block.samples.subspan(at,bytes_per_sample),page_);
                    at+=bytes_per_sample;
                    auto& a=acc_[c];auto& s=a.stats;
                    if(std::isfinite(value)){
                        if(!s.finite){s.minimum=value;s.maximum=value;}
                        else {s.minimum=std::min(s.minimum,value);s.maximum=std::max(s.maximum,value);}
                        ++s.finite;
                        const auto delta=value-s.mean;
                        s.mean+=delta/static_cast<double>(s.finite);
                        a.m2+=delta*(value-s.mean);
                        if(!std::isfinite(s.mean)||!std::isfinite(a.m2))
                            throw std::runtime_error("Native TIFF moments exceed binary64 range");
                    }else{
                        ++s.nonfinite;
                        if(std::isnan(value))++s.nan;
                        else if(value>0)++s.positive_infinity;
                        else ++s.negative_infinity;
                    }
                    const auto li=static_cast<std::size_t>(y)*page_.channels+c;
                    const auto ai=static_cast<std::size_t>(x)*page_.channels+c;
                    if(x)edge(value,left_[li],a.hmean,s.horizontal_pairs);
                    if(y)edge(value,above_[ai],a.vmean,s.vertical_pairs);
                    left_[li]=value;above_[ai]=value;
                }
        pixels_+=count;bytes_+=block.samples.size();
    }
    PageStatistics finish(){
        if(finished_||pixels_!=multiply(page_.width,page_.height))
            throw std::runtime_error("Incomplete native TIFF statistics");
        finished_=true;
        PageStatistics out{page_,pixels_,bytes_,{}};
        for(unsigned c=0;c<page_.channels;++c){
            auto& a=acc_[c];
            a.stats.variance=a.stats.finite?std::max(0.,a.m2/static_cast<double>(a.stats.finite)):0.;
            a.stats.horizontal_mean_absolute_difference=a.hmean;
            a.stats.vertical_mean_absolute_difference=a.vmean;
            out.channel[c]=a.stats;
        }
        return out;
    }
};
} // namespace media::native_tiff
