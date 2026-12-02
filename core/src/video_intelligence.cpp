#include "media/video_intelligence.hpp"
#include "media/binary_protocol.hpp"
#include <stdexcept>
#include <algorithm>
namespace media {
std::vector<VideoSample> parse_video_samples(std::span<const std::byte> payload,unsigned period,unsigned first){
    if(!video_period_supported(period))throw std::invalid_argument("Unsupported video sample period");
    if(payload.size()<4)throw std::invalid_argument("Missing video sample count");
    const auto count=wire_read(payload,0);
    if(first>=video_timeline_limit||!count||count>video_sample_limit||count>video_timeline_limit-first||payload.size()!=4+static_cast<std::size_t>(count)*video_sample_wire_bytes)
        throw std::invalid_argument("Invalid video sample extent");
    std::vector<VideoSample> result;result.reserve(count);
    std::uint32_t last{};
    for(std::uint32_t i=0;i<count;++i){
        const auto item=payload.subspan(4+static_cast<std::size_t>(i)*video_sample_wire_bytes,video_sample_wire_bytes);
        const auto nominal=wire_read(item,0),actual=wire_read(item,4),w=wire_read(item,8),h=wire_read(item,12);
        if(nominal!=(first+i)*period||actual<nominal||actual-nominal>period/2||(i&&actual<=last)||
            !w||!h||w>8192||h>8192)
            throw std::invalid_argument("Invalid video sample timestamp or geometry");
        VideoSample sample{{nominal,{w,h,{}}},actual};
        for(unsigned k=0;k<visual_dimensions;++k)
            sample.frame.grid.values[k]=static_cast<float>(std::to_integer<unsigned>(item[16+k]))/255.0f;
        for(unsigned k=0;k<detail_side*detail_side;++k)
            sample.detail.luma[k]=static_cast<float>(std::to_integer<unsigned>(item[video_detail_offset+k]))/255.0f;
        std::copy_n(item.begin()+video_rgb_detail_offset,sample.rgb_detail.size(),sample.rgb_detail.begin());
        for(unsigned k=0;k<detail_side*detail_side;++k){
            const auto p=3*k;
            const auto expected=(77u*std::to_integer<unsigned>(sample.rgb_detail[p])+150u*std::to_integer<unsigned>(sample.rgb_detail[p+1])+
                29u*std::to_integer<unsigned>(sample.rgb_detail[p+2])+128)/256;
            if(expected!=std::to_integer<unsigned>(item[video_detail_offset+k]))
                throw std::invalid_argument("Inconsistent video detail channels");
        }
        sample.color_profile=wire_read(item,video_color_offset);
        if(sample.color_profile>3)throw std::invalid_argument("Invalid video color profile");
        sample.has_detail=true;
        result.push_back(sample);last=actual;
    }
    return result;
}
VideoMatch compare_video(const VideoObservation& left,const VideoObservation& right,
    double threshold,std::size_t minimum,std::stop_token stop){
    if(left.period_ms!=right.period_ms||!video_period_supported(left.period_ms)||
       left.samples.empty()||right.samples.empty()||left.samples.size()>video_sample_limit||right.samples.size()>video_sample_limit)
        throw std::invalid_argument("Incompatible video observations");
    std::vector<FrameSignature> a,b;
    const auto convert=[&](const VideoObservation& input,std::vector<FrameSignature>& output){
        output.reserve(input.samples.size());
        std::uint64_t nominal{};std::uint32_t last{};
        for(const auto& sample:input.samples){
            if(stop.stop_requested())throw Cancelled{};
            if(sample.frame.milliseconds!=nominal||sample.actual_milliseconds<nominal||
               sample.actual_milliseconds-nominal>input.period_ms/2||(!output.empty()&&sample.actual_milliseconds<=last))
                throw std::invalid_argument("Invalid video observation timeline");
            output.push_back(sample.frame);nominal+=input.period_ms;last=sample.actual_milliseconds;
        }
    };
    convert(left,a);convert(right,b);
    const auto match=match_clip(a,b,threshold,minimum,stop);
    return {match,static_cast<double>(match.frames)/static_cast<double>(a.size()),
        static_cast<double>(match.frames)/static_cast<double>(b.size())};
}
}
