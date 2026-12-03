#include "video_processing/video_intelligence.hpp"
#include "video_processing/video_sampling_clock.hpp"
#include "video_processing/frame_cadence.hpp"
#include "video_processing/video_geometry.hpp"
#include "video_processing/video_rgb_surface.hpp"
#include "video_processing/video_yuv_surface.hpp"
#include "video_processing/vp9_color_header.hpp"
#include "video_processing/video_review.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include <iostream>
#include <stdexcept>
namespace {
void require(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
template<class F>void reject(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("Invalid video accepted");}
}
int main(){
    try{
        // Deliberately asymmetric frame, padded rows, and a nonzero buffer
        // offset. Both memory orientations must produce identical RGB bins.
        const auto surface_geometry=media::video_geometry(8,8);
        std::vector<std::byte> top_down(7+40*8),bottom_up(7+40*8);
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x){
            const std::array pixel{std::byte{static_cast<unsigned char>(3*y+x)},
                std::byte{static_cast<unsigned char>(7*x+2*y)},
                std::byte{static_cast<unsigned char>(20*y+x)},std::byte{255}};
            for(unsigned c=0;c<4;++c){
                top_down[7+40*y+4*x+c]=pixel[c];
                bottom_up[7+40*(7-y)+4*x+c]=pixel[c];
            }
        }
        const auto top_grid=media::video_rgb_grid(media::VideoRgbSurface(top_down,7,40,8,8),surface_geometry);
        const auto bottom_grid=media::video_rgb_grid(media::VideoRgbSurface(bottom_up,7+40*7,-40,8,8),surface_geometry);
        require(top_grid==bottom_grid,"Signed physical stride parity");
        require(top_grid[0]==std::byte{0}&&top_grid[7*8*3]==std::byte{140}&&
            top_grid[7*3+1]==std::byte{49},"Asymmetric RGB orientation oracle");
        reject([&]{static_cast<void>(media::VideoRgbSurface(top_down,0,-40,8,8));});
        reject([&]{static_cast<void>(media::VideoRgbSurface(top_down,7,31,8,8));});
        reject([&]{static_cast<void>(media::VideoRgbSurface(top_down,47,40,8,8));});
        const auto crop_grid=media::video_rgb_grid(media::VideoRgbSurface(top_down,7,40,8,8),
            media::video_geometry(8,8,media::VideoRect{2,2,4,4}));
        require(crop_grid[0]==std::byte{42},"Visible aperture excludes padding");
        using media::VideoYuvMatrix;using media::VideoYuvRange;
        // Real profile-0 VP9 key-frame prefix; the fifth byte encodes
        // the matrix and range before frame dimensions.
        std::array vp9_prefix{std::byte{0x82},std::byte{0x49},std::byte{0x83},std::byte{0x42},std::byte{0x40}};
        auto declared=media::parse_vp9_color_header(vp9_prefix);
        require(declared.matrix==VideoYuvMatrix::bt709&&declared.range==VideoYuvRange::limited,
            "VP9 BT.709 limited header");
        vp9_prefix[4]=std::byte{0x50};
        declared=media::parse_vp9_color_header(vp9_prefix);
        require(declared.matrix==VideoYuvMatrix::bt709&&declared.range==VideoYuvRange::full,
            "VP9 BT.709 full header");
        vp9_prefix[4]=std::byte{0x20};
        require(media::parse_vp9_color_header(vp9_prefix).matrix==VideoYuvMatrix::bt601,"VP9 BT.601 header");
        vp9_prefix[4]=std::byte{0};
        require(!media::parse_vp9_color_header(vp9_prefix).matrix,"VP9 unspecified matrix fallback");
        reject([&]{static_cast<void>(media::parse_vp9_color_header(std::span(vp9_prefix).first(4)));});
        vp9_prefix[4]=std::byte{0xe0};
        reject([&]{static_cast<void>(media::parse_vp9_color_header(vp9_prefix));});
        vp9_prefix[4]=std::byte{0x40};
        vp9_prefix[0]=std::byte{0x86};
        reject([&]{static_cast<void>(media::parse_vp9_color_header(vp9_prefix));});
        vp9_prefix[0]=std::byte{0xa2};
        reject([&]{static_cast<void>(media::parse_vp9_color_header(vp9_prefix));});
        vp9_prefix[0]=std::byte{0x82};vp9_prefix[3]=std::byte{0};
        reject([&]{static_cast<void>(media::parse_vp9_color_header(vp9_prefix));});
        constexpr media::VideoYuvColor limited601{VideoYuvMatrix::bt601,VideoYuvRange::limited};
        constexpr media::VideoYuvColor limited709{VideoYuvMatrix::bt709,VideoYuvRange::limited};
        constexpr media::VideoYuvColor full601{VideoYuvMatrix::bt601,VideoYuvRange::full};
        require(media::video_yuv_rgb(16,128,128,limited601)==std::array<unsigned,3>{0,0,0},
            "Limited range black");
        require(media::video_yuv_rgb(235,128,128,limited601)==std::array<unsigned,3>{255,255,255},
            "Limited range white");
        require(media::video_yuv_rgb(16,128,128,full601)==std::array<unsigned,3>{16,16,16},
            "Full range must not expand limited levels");
        require(media::video_yuv_rgb(235,128,128,full601)==std::array<unsigned,3>{235,235,235},
            "Full range white level");
        const auto red601=media::video_yuv_rgb(81,90,240,limited601);
        const auto red709=media::video_yuv_rgb(63,102,240,limited709);
        require(red601[0]>=253&&red601[1]<=2&&red601[2]<=2,"BT.601 red");
        require(red709[0]>=253&&red709[1]<=2&&red709[2]<=2,"BT.709 red");
        require(media::video_yuv_rgb(81,90,240,limited709)!=red601,"Distinct color matrices");
        std::vector<std::byte> nv12(12*8+12*4,std::byte{255});
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)
            nv12[y*12+x]=std::byte{static_cast<unsigned char>(y<4?16:235)};
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<8;++x)nv12[12*8+y*12+x]=std::byte{128};
        const auto yuv_grid=media::video_nv12_grid(nv12,12,surface_geometry,limited601);
        require(yuv_grid[0]==std::byte{0}&&yuv_grid[7*8*3]==std::byte{255},"Padded NV12 orientation");
        const auto visible_yuv=media::video_nv12_grid(nv12,12,
            media::video_geometry(8,8,media::VideoRect{0,4,8,4}),limited601);
        for(const auto value:visible_yuv)require(value==std::byte{255},"NV12 aperture");
        reject([&]{static_cast<void>(media::video_nv12_grid(std::span(nv12).first(nv12.size()-1),
            12,surface_geometry,limited601));});
        reject([&]{static_cast<void>(media::video_nv12_grid(nv12,7,surface_geometry,limited601));});
        reject([&]{static_cast<void>(media::video_nv12_grid(nv12,12,
            media::video_geometry(7,8),limited601));});
        const auto native_geometry=media::video_geometry(160,120);
        const auto padded=media::video_output_geometry(160,128,{},native_geometry);
        require(padded.visible==media::VideoRect{0,0,160,120},"H264 padded surface");
        const auto explicit_crop=media::video_output_geometry(176,128,media::VideoRect{8,4,160,120},native_geometry);
        require(explicit_crop.visible==media::VideoRect{8,4,160,120},"Explicit display aperture");
        const auto coded=media::video_geometry(160,128,media::VideoRect{0,0,160,120});
        require(media::video_output_geometry(160,120,{},coded).visible==native_geometry.visible,"Already cropped output");
        reject([&]{static_cast<void>(media::video_geometry(160,128,media::VideoRect{0,9,160,120}));});
        reject([&]{static_cast<void>(media::video_output_geometry(160,144,{},native_geometry));});
        reject([&]{static_cast<void>(media::video_geometry(8192,8192));});
        media::VideoGeometryGuard guard;
        guard.observe(native_geometry);guard.observe(padded);guard.observe(explicit_crop);
        reject([&]{guard.observe(media::video_geometry(320,240));});
        // Exercise the actual sampling clock on 120 frames at 10 fps,
        // with a 200 ms composition offset and an exclusive end boundary.
        for(const unsigned period:{1000u,5000u}){
            for(const std::int64_t origin:{0ll,2000000ll}){
                for(const std::uint64_t duration:{0ull,120000000ull}){
                    media::VideoSamplingClock clock(period,2048,duration);
                    for(int i=0;i<120;++i){
                        const auto point=clock.observe(origin+static_cast<std::int64_t>(i)*1000000);
                        if(point)require(point->nominal_ms==point->actual_ms,"Relative sampling timestamp");
                    }
                    require(clock.count()==(period==1000?12u:3u),"Offset sampling count");
                    if(duration)require(!clock.observe(origin+120000000),"Exclusive end sampled");
                }
            }
        }
        media::VideoSamplingClock short_clock(1000,2048,20000000);
        for(int i=0;i<20;++i)static_cast<void>(short_clock.observe(2000000+i*1000000ll));
        require(short_clock.count()==2&&!short_clock.observe(22000000),"Short clip endpoint");
        media::VideoSamplingClock invalid_clock(1000,2048);
        static_cast<void>(invalid_clock.observe(2000000));
        reject([&]{static_cast<void>(invalid_clock.observe(1000000));});
        reject([&]{static_cast<void>(invalid_clock.observe(18000000));});
        media::VideoSamplingClock bounded_clock(1000,1);
        static_cast<void>(bounded_clock.observe(0));
        reject([&]{static_cast<void>(bounded_clock.observe(10000000));});
        // A valid low-rate timeline cannot be oversampled into independent
        // decoded frames. Distinguish that from an exhausted sampling budget.
        media::VideoSamplingClock low_rate(1000,32);
        media::VideoSamplingClock over_sampled(250,32);
        bool cadence_unavailable=false;
        for(unsigned i=0;i<8;++i){
            const auto timestamp=static_cast<std::int64_t>(i)*10000000;
            const auto point=low_rate.observe(timestamp);
            require(point&&point->actual_ms==i*1000,"Low-rate primary sampling");
            if(!cadence_unavailable){
                try{static_cast<void>(over_sampled.observe(timestamp));}
                catch(const media::VideoSamplingCadenceUnavailable&){cadence_unavailable=true;}
            }
        }
        require(cadence_unavailable&&low_rate.count()==8,"Independent low-rate frames and explicit cadence rejection");
        media::VideoSamplingClock exhausted_clock(250,1);
        static_cast<void>(exhausted_clock.observe(0));
        bool budget_rejected=false;
        try{static_cast<void>(exhausted_clock.observe(2500000));}
        catch(const media::VideoSamplingCadenceUnavailable&){throw std::runtime_error("Budget error misclassified as cadence");}
        catch(const std::runtime_error&){budget_rejected=true;}
        require(budget_rejected,"Sampling budget fails closed");
        media::VideoSamplingClock all_clock(0,32);
        media::FrameCadenceAnalyzer cadence_test;
        for(unsigned i=0;i<12;++i){
            const auto timestamp=i*40+(i>=8?80u:0u);
            const auto point=all_clock.observe(static_cast<std::int64_t>(timestamp)*10000);
            require(point&&point->actual_ms==timestamp&&point->nominal_ms==timestamp,"All-frame timestamp parity");
            cadence_test.append(timestamp,i==3||i==4?1.:.8);
        }
        const auto flat_pyramid=media::analyze_quality_pyramid(65,63,[](unsigned,unsigned){return .4;});
        const auto checker_pyramid=media::analyze_quality_pyramid(65,63,[](unsigned x,unsigned y){
            return ((x/8+y/8)&1u)?.8:.2;
        });
        require(flat_pyramid[0].edge==0&&flat_pyramid[1].edge==0&&
            checker_pyramid[0].edge>0&&checker_pyramid[1].edge>0,"Native odd-extent quality pyramid");
        const auto timing=cadence_test.finish();
        require(timing.frames==12&&timing.regular_cadence_supported&&timing.nominal_fps==25&&
            timing.long_gap_candidates==1&&timing.missing_nominal_slots==2&&timing.bracketed_hold_runs==1,
            "Cadence and bracketed hold evidence");
        reject([&]{static_cast<void>(all_clock.observe(0));});
        media::FrameCadenceAnalyzer static_test;
        for(unsigned i=0;i<12;++i)static_test.append(i*40,1.);
        require(static_test.finish().bracketed_hold_runs==0,"Static content is not a proven freeze");
        const auto make_video=[](std::initializer_list<unsigned> ids,unsigned period=1000){
            media::VideoObservation v{{},period,{}};
            for(auto id:ids){
                media::VisualGrid g{160,120,{}};
                for(unsigned k=0;k<media::visual_dimensions;++k)
                    g.values[k]=static_cast<float>((k*31u+id*59u+(k%7u)*id*17u)%251u)/250.f;
                const auto t=static_cast<unsigned>(v.samples.size())*period;
                v.samples.push_back({{t,g},t});
            }
            return v;
        };
        const auto slow=make_video({1,2,3,4,5,6,7,8,9});
        const auto fast=make_video({1,3,5,7,9});
        const auto speed=media::review_video(slow,fast);
        require(speed.segments.size()==1&&speed.segments[0].matched==5&&speed.segments[0].speed_ratio==2,
            "2x speed review");
        const auto edited=make_video({1,2,3,99,98,97,7,8,9});
        const auto segments=media::review_video(slow,edited);
        require(segments.segments.size()==2&&segments.segments[0].matched==3&&segments.segments[1].matched==3,
            "Disjoint edited intervals");
        auto cropped=slow;
        for(auto& sample:cropped.samples){
            const auto source=sample.frame.grid;
            for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)for(unsigned channel=0;channel<3;++channel)
                sample.frame.grid.values[(y*8+x)*3+channel]=source.values[((y/2+2)*8+x/2+2)*3+channel];
        }
        const auto crop_match=media::review_video(slow,cropped);
        require(crop_match.segments.size()==1&&crop_match.segments[0].matched==9&&
            crop_match.segments[0].mode==media::VideoSpatialMode::left_center_crop,"Center crop pooling");
        require(media::review_video(slow,make_video({41,42,43,44,45})).segments.empty(),"Advanced unrelated negative");
        auto watermarked=slow;
        for(auto& sample:watermarked.samples)for(unsigned c=0;c<3;++c)
            sample.frame.grid.values[c]=1-sample.frame.grid.values[c];
        const auto watermark=media::review_video(slow,watermarked);
        require(!watermark.segments.empty()&&watermark.segments[0].matched==9,"Corner overlay review");
        const auto short_a=make_video({1,2,3,4,5,6},250);
        const auto short_b=make_video({2,3,4,5},250);
        require(media::review_video(short_a,short_b).segments.size()==1,"Short clip review");
        auto flat=short_a;
        for(auto& sample:flat.samples)sample.frame.grid.values.fill(.3f);
        require(media::review_video(flat,flat).segments.empty(),"Flat short clip rejected");
        media::VideoSamplingClock long_clock(1000,media::video_timeline_limit,30000000000ull);
        for(unsigned i=0;i<3000;++i){
            const auto point=long_clock.observe(static_cast<std::int64_t>(i)*10000000);
            require(point&&point->nominal_ms==i*1000,"Long sample timestamp");
        }
        require(long_clock.count()==3000,"Extended clock exceeds old page limit");
        media::VideoSamplingClock fine_clock(250,2048,20000000);
        for(int i=0;i<40;++i)static_cast<void>(fine_clock.observe(i*500000ll));
        require(fine_clock.count()==8,"250ms sampling count");
        std::vector<std::byte> bytes(4+3*media::video_sample_wire_bytes);
        media::wire_write(bytes,0,3);
        for(unsigned i=0;i<3;++i){
            auto item=std::span(bytes).subspan(4+i*media::video_sample_wire_bytes,media::video_sample_wire_bytes);
            media::wire_write(item,0,i*1000);media::wire_write(item,4,i*1000+20);
            media::wire_write(item,8,1920);media::wire_write(item,12,1080);
            for(unsigned c=0;c<media::visual_dimensions;++c)item[16+c]=static_cast<std::byte>(i*100);
            for(unsigned c=0;c<media::detail_side*media::detail_side;++c)
                item[media::video_detail_offset+c]=static_cast<std::byte>((c+i)%256);
            for(unsigned c=0;c<media::detail_side*media::detail_side*3;++c)
                item[media::video_rgb_detail_offset+c]=static_cast<std::byte>((c/3+i)%256);
        }
        auto samples=media::parse_video_samples(bytes,1000);
        auto high=bytes;
        for(unsigned i=0;i<3;++i){
            auto item=std::span(high).subspan(4+i*media::video_sample_wire_bytes,media::video_sample_wire_bytes);
            media::wire_write(item,media::video_color_offset,2);
            for(std::size_t k=0;k<media::visual_dimensions;++k){
                const auto v=std::to_integer<unsigned>(item[16+k])*257u;
                item[media::video_precise_visual_offset+k*2]=static_cast<std::byte>(v&255u);
                item[media::video_precise_visual_offset+k*2+1]=static_cast<std::byte>(v>>8);
            }
            for(std::size_t k=0;k<media::video_precise_channels;++k){
                const auto v=std::to_integer<unsigned>(item[media::video_rgb_detail_offset+k])*257u;
                item[media::video_precise_offset+k*2]=static_cast<std::byte>(v&255u);
                item[media::video_precise_offset+k*2+1]=static_cast<std::byte>(v>>8);
            }
        }
        const auto hdr=media::parse_video_samples(high,1000);
        require(hdr[1].color_profile==2&&hdr[1].precise_rgb16[0]==257&&
            media::video_precise_rgb(hdr[1]).size()==media::video_precise_channels,"HDR detail transport");
        auto invalid=high;invalid[4+media::video_precise_offset+1]=std::byte{255};
        reject([&]{static_cast<void>(media::parse_video_samples(invalid,1000));});
        std::vector<std::byte> geo_packet(4+media::video_geometry_sample_wire_bytes);
        media::wire_write(geo_packet,0,1);
        std::copy_n(bytes.begin()+4,media::video_sample_wire_bytes,geo_packet.begin()+4);
        const auto geo_offset=4+media::video_geometry_offset;
        media::wire_write(geo_packet,geo_offset,1);
        media::wire_write(geo_packet,geo_offset+4,250000);
        media::wire_write(geo_packet,geo_offset+8,750000);
        media::wire_write(geo_packet,geo_offset+12,10417);
        std::fill_n(geo_packet.begin()+static_cast<std::ptrdiff_t>(geo_offset+16),64,std::byte{140});
        const auto geo_samples=media::parse_video_samples(geo_packet,1000,0,true);
        require(geo_samples.size()==1&&geo_samples.front().geometry&&geo_samples.front().geometry->points.size()==1&&
                geo_samples.front().geometry->points.front().descriptor[0]==12,"Geometry wire round trip");
        reject([&]{static_cast<void>(media::parse_video_samples(geo_packet,1000));});
        auto geo_corrupt=geo_packet;geo_corrupt.back()=std::byte{1};
        reject([&]{static_cast<void>(media::parse_video_samples(geo_corrupt,1000,0,true));});
        geo_corrupt=geo_packet;media::wire_write(geo_corrupt,geo_offset,49);
        reject([&]{static_cast<void>(media::parse_video_samples(geo_corrupt,1000,0,true));});
        auto shifted=bytes;
        for(unsigned i=0;i<3;++i){
            auto item=std::span(shifted).subspan(4+i*media::video_sample_wire_bytes,media::video_sample_wire_bytes);
            media::wire_write(item,0,(2048+i)*1000);
            media::wire_write(item,4,(2048+i)*1000);
        }
        const auto page=media::parse_video_samples(shifted,1000,2048);
        require(page.front().frame.milliseconds==2048000&&page.size()==3,"Nonzero page ordinal");
        reject([&]{static_cast<void>(media::parse_video_samples(shifted,1000,2047));});
        require(samples.size()==3&&samples[2].actual_milliseconds==2020,"Sample parse");
        require(samples[2].has_detail&&samples[2].detail.luma[253]==1.f&&samples[2].detail.luma[254]==0.f,
            "Fine structure wire sample");
        require(samples[2].rgb_detail[253*3+2]==std::byte{255},"RGB detail wire sample");
        auto inconsistent=bytes;inconsistent[4+media::video_detail_offset]=std::byte{1};
        reject([&]{static_cast<void>(media::parse_video_samples(inconsistent,1000));});
        std::vector<std::byte> legacy(4+3*(16+media::visual_dimensions));
        media::wire_write(legacy,0,3);
        reject([&]{static_cast<void>(media::parse_video_samples(legacy,1000));});
        media::VideoObservation a{{},1000,samples},b=a;
        auto match=media::compare_video(a,b,.99,3);
        require(match.alignment.frames==3&&match.left_coverage==1&&match.right_coverage==1,"Video self match");
        auto single=a;single.samples.resize(1);
        const auto short_match=media::compare_video(single,a,.99,1);
        require(short_match.alignment.frames==1&&short_match.left_coverage==1&&short_match.right_coverage>0.33&&short_match.right_coverage<0.34,"Singleton comparison");
        require(media::compare_video(single,a,.99,3).alignment.frames==0,"Singleton is not a three-frame match");
        const auto reverse=media::compare_video(a,single,.99,1);
        require(reverse.alignment.frames==1&&reverse.right_coverage==1,"Reverse singleton comparison");
        auto bad=bytes;media::wire_write(bad,8,501);
        reject([&]{static_cast<void>(media::parse_video_samples(bad,1000));});
        reject([&]{static_cast<void>(media::parse_video_samples(std::span(bytes).first(bytes.size()-1),1000));});
        reject([&]{static_cast<void>(media::parse_video_samples(bytes,2000));});
        b.samples[1].actual_milliseconds=999;
        reject([&]{static_cast<void>(media::compare_video(a,b,.99,1));});
        std::cout<<"Video wire and timeline tests passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
