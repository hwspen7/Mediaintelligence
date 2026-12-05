#include "video_processing/video_intelligence.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include <stdexcept>
#include <algorithm>
namespace media {
std::vector<VideoSample> parse_video_samples(std::span<const std::byte> payload,unsigned period,unsigned first,bool full_geometry){
    const auto stride=period==video_all_frames_period?video_all_frames_wire_bytes:full_geometry?video_geometry_sample_wire_bytes:video_sample_wire_bytes;
    if(!video_period_supported(period)&&(period!=video_all_frames_period||full_geometry))throw std::invalid_argument("Unsupported video sample period");
    if(payload.size()<4)throw std::invalid_argument("Missing video sample count");
    const auto count=wire_read(payload,0);
    if(first>=video_timeline_limit||!count||count>video_sample_limit||count>video_timeline_limit-first||payload.size()!=4+static_cast<std::size_t>(count)*stride)
        throw std::invalid_argument("Invalid video sample extent");
    std::vector<VideoSample> result;result.reserve(count);
    std::uint32_t last{};
    for(std::uint32_t i=0;i<count;++i){
        const auto item=payload.subspan(4+static_cast<std::size_t>(i)*stride,stride);
        const auto nominal=wire_read(item,0),actual=wire_read(item,4),w=wire_read(item,8),h=wire_read(item,12);
        const bool invalid_time=period==video_all_frames_period?
            (nominal!=actual||(!first&&!i&&actual!=0)):
            (nominal!=(first+i)*period||actual<nominal||actual-nominal>period/2);
        if(invalid_time||(i&&actual<=last)||!w||!h||w>8192||h>8192)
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
        sample.source_codec=static_cast<SourceCodec>(wire_read(item,video_codec_offset));
        sample.container_tags=static_cast<SourceTagPresence>(wire_read(item,video_tags_offset));
        sample.source_transfer=static_cast<SourceTransfer>(wire_read(item,video_transfer_offset));
        sample.source_hdr_metadata=wire_read(item,video_hdr_metadata_offset);
        sample.source_bit_depth=wire_read(item,video_source_depth_offset);
        if(!video_codec_id(sample.source_codec)||!tag_presence_valid(sample.container_tags)||!source_transfer_valid(sample.source_transfer)||
            sample.source_hdr_metadata>15||sample.source_bit_depth>32)
            throw std::invalid_argument("Invalid original video stream metadata");
        sample.color_profile=wire_read(item,video_color_offset);
        if(sample.color_profile>6)throw std::invalid_argument("Invalid video color profile");
        for(std::size_t k=0;k<sample.precise_rgb16.size();++k){
            const auto at=video_precise_offset+k*2;
            const auto v=std::to_integer<unsigned>(item[at])|(std::to_integer<unsigned>(item[at+1])<<8);
            if(!sample.color_profile&&v)throw std::invalid_argument("Unexpected high-depth video payload");
            if(sample.color_profile&&std::abs(static_cast<int>((v+128)/257)-static_cast<int>(std::to_integer<unsigned>(sample.rgb_detail[k])))>1)
                throw std::invalid_argument("Inconsistent high-depth video preview");
            sample.precise_rgb16[k]=static_cast<std::uint16_t>(v);
        }
        for(std::size_t k=0;k<visual_dimensions;++k){
            const auto at=video_precise_visual_offset+k*2;
            const auto v=std::to_integer<unsigned>(item[at])|(std::to_integer<unsigned>(item[at+1])<<8);
            if(!sample.color_profile&&v)throw std::invalid_argument("Unexpected high-depth visual grid");
            if(sample.color_profile&&std::abs(static_cast<int>((v+128)/257)-static_cast<int>(std::to_integer<unsigned>(item[16+k])))>1)
                throw std::invalid_argument("Inconsistent high-depth visual grid");
            if(sample.color_profile)sample.frame.grid.values[k]=v/65535.f;
        }
        if(sample.color_profile)for(std::size_t pixel=0;pixel<sample.detail.luma.size();++pixel){
            const auto at=pixel*3;
            sample.detail.luma[pixel]=static_cast<float>((77.*sample.precise_rgb16[at]+150.*sample.precise_rgb16[at+1]+29.*sample.precise_rgb16[at+2])/(256.*65535.));
        }
        const auto quality=wire_read(item,video_quality_offset);
        if(quality>1)throw std::invalid_argument("Invalid video quality flag");
        if(quality){
            const auto field=[&](unsigned metric){return wire_read(item,video_quality_offset+4+metric*4);};
            const auto unit=[&](unsigned metric,double maximum){
                const auto value=field(metric)/1000000.;
                if(value>maximum)throw std::invalid_argument("Invalid video quality metric");
                return value;
            };
            PixelQuality q;
            q.mean_luma=unit(0,1);q.luma_stddev=unit(1,1);
            q.laplacian_energy=unit(2,16);q.edge_energy=unit(3,2);
            q.flat_noise=unit(4,4);q.block_ratio=unit(5,4294.967295);q.clipped_fraction=unit(6,1);
            q.noise_samples=field(7);q.block_samples=field(8);
            q.pixels=static_cast<std::uint64_t>(w)*h;
            if(q.noise_samples>q.pixels||q.block_samples>2*q.pixels)
                throw std::invalid_argument("Invalid quality sample counts");
            auto& p=q.perceptual;
            p.blur=unit(9,1);p.blur_support=unit(10,1);p.noise_mad=unit(11,1);
            p.weak_grid=unit(12,1);p.grid_support=unit(13,1);p.ringing=unit(14,1);
            p.noise_samples=field(15);
            if(p.noise_samples>q.pixels||(p.blur_support==0&&p.blur>0)||
                (p.grid_support==0&&p.weak_grid>0))throw std::invalid_argument("Invalid perceptual quality support");
            sample.pixel_quality=q;
        }else for(unsigned k=1;k<17;++k)
            if(wire_read(item,video_quality_offset+k*4))throw std::invalid_argument("Unexpected quality payload");
        if(full_geometry){
            const auto points=wire_read(item,video_geometry_offset);
            if(points>video_geometry_point_limit)throw std::invalid_argument("Invalid geometry point count");
            LocalFeatures geometry{video_geometry_side,video_geometry_side,{}};
            geometry.points.reserve(points);
            for(std::size_t k=0;k<points;++k){
                const auto offset=video_geometry_offset+4+k*video_geometry_point_bytes;
                const auto x=wire_read(item,offset),y=wire_read(item,offset+4),scale=wire_read(item,offset+8);
                if(x>1000000||y>1000000||!scale||scale>1000000)throw std::invalid_argument("Invalid geometry point coordinates");
                LocalPoint point{static_cast<float>(x)/1000000.f,static_cast<float>(y)/1000000.f,static_cast<float>(scale)/1000000.f,{}};
                unsigned energy{};
                for(std::size_t d=0;d<point.descriptor.size();++d){
                    const auto value=static_cast<int>(std::to_integer<unsigned>(item[offset+12+d]))-128;
                    if(value==-128)throw std::invalid_argument("Invalid geometry descriptor");
                    point.descriptor[d]=static_cast<std::int8_t>(value);energy+=static_cast<unsigned>(value*value);
                }
                if(energy<4000||energy>16000)throw std::invalid_argument("Invalid geometry descriptor energy");
                geometry.points.push_back(point);
            }
            const auto used=video_geometry_offset+4+static_cast<std::size_t>(points)*video_geometry_point_bytes;
            if(std::any_of(item.begin()+static_cast<std::ptrdiff_t>(used),item.end(),[](std::byte x){return x!=std::byte{0};}))
                throw std::invalid_argument("Unexpected geometry padding");
            local_detail::validate(geometry);sample.geometry=std::move(geometry);
        }
        if(period==video_all_frames_period){
            if(!sample.pixel_quality)throw std::invalid_argument("Missing all-frame quality evidence");
            QualityPyramid pyramid{};
            for(unsigned k=0;k<2;++k){
                const auto offset=video_sample_wire_bytes+k*28;
                const auto get=[&](unsigned i,double maximum){
                    const auto value=wire_read(item,offset+4*i)/1000000.;
                    if(value>maximum)throw std::invalid_argument("Invalid pyramid quality metric");
                    return value;
                };
                auto& p=pyramid[k];
                p={get(0,1),get(1,1),get(2,1),get(3,1),get(4,1),get(5,2),wire_read(item,offset+24)};
                const auto factor=2u<<k;
                if(p.noise_samples>static_cast<std::uint64_t>((w+factor-1)/factor)*((h+factor-1)/factor)||
                   (!p.blur_support&&p.blur))throw std::invalid_argument("Invalid pyramid quality support");
            }
            sample.quality_pyramid=pyramid;
        }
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
