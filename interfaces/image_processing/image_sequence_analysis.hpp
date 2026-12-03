#pragma once
#include "image_processing/image_sequence_ipc.hpp"
#include "image_processing/high_precision_color.hpp"
#include "perceptual_quality/quality_analysis.hpp"
#include <numeric>

namespace media::sequence {
inline constexpr std::size_t grid_side=8,grid_dimensions=grid_side*grid_side*4;
struct FrameEvidence {
    std::uint32_t width{},height{};
    Duration duration{};
    std::string rgba_sha256;
    // Premultiplied review-space RGB and alpha. FrameColor records whether
    // the source was color-converted or is still native/unmanaged.
    std::array<double,grid_dimensions> grid{};
    VisualGrid white_grid;
    PixelQuality black_background,white_background;
    double transparent_fraction{},mean_alpha{};
    FrameColor color{};
};
struct SequenceObservation {
    Summary summary;
    std::string source_sha256;
    std::vector<FrameEvidence> frames;
};

inline FrameEvidence analyze_frame(const PageView& page,std::stop_token stop={}) {
    const auto count=pixels(page.width,page.height,Limits{});
    if(count>bmp_ipc_limit/8||page.rgba16le.size()!=count*8)
        throw std::invalid_argument("Invalid sequence analysis pixel extent");
    FrameEvidence result;
    result.width=page.width;result.height=page.height;result.duration=page.control.duration;result.color=page.color;
    std::vector<double> luma(count);
    std::uint64_t transparent=0,alpha_sum=0;
    for(std::uint32_t y=0;y<page.height;++y){
        if(stop.stop_requested())throw Cancelled{};
        for(std::uint32_t x=0;x<page.width;++x){
            const auto i=static_cast<std::size_t>(y)*page.width+x;
            const auto p=pixel_at(page.rgba16le,i);
            const auto alpha=static_cast<double>(p.a)/65535.;
            transparent+=p.a==0?1u:0u;
            alpha_sum+=p.a;
            if(page.color==FrameColor::native)luma[i]=(77.*p.r+150.*p.g+29.*p.b)/(256.*65535.)*alpha;
            else luma[i]=(77.*color::composite_srgb(p.r/65535.,alpha,0.)+150.*color::composite_srgb(p.g/65535.,alpha,0.)+29.*color::composite_srgb(p.b/65535.,alpha,0.))/256.;
        }
    }
    result.mean_alpha=static_cast<double>(alpha_sum)/(65535.*static_cast<double>(count));
    result.transparent_fraction=static_cast<double>(transparent)/static_cast<double>(count);
    const auto at=[&](unsigned x,unsigned y){return luma[static_cast<std::size_t>(y)*page.width+x];};
    result.black_background=quality_detail::analyze(page.width,page.height,at,stop);
    for(std::uint32_t y=0;y<page.height;++y){
        if(stop.stop_requested())throw Cancelled{};
        for(std::uint32_t x=0;x<page.width;++x){
            const auto i=static_cast<std::size_t>(y)*page.width+x;
            const auto p=pixel_at(page.rgba16le,i);
            if(page.color==FrameColor::native)luma[i]=std::clamp(luma[i]+(65535.-p.a)/65535.,0.,1.);
            else luma[i]=(77.*color::composite_srgb(p.r/65535.,p.a/65535.)+150.*color::composite_srgb(p.g/65535.,p.a/65535.)+29.*color::composite_srgb(p.b/65535.,p.a/65535.))/256.;
        }
    }
    result.white_background=quality_detail::analyze(page.width,page.height,at,stop);
    result.white_grid.width=page.width;result.white_grid.height=page.height;
    for(std::size_t gy=0;gy<grid_side;++gy){
        if(stop.stop_requested())throw Cancelled{};
        const auto y0=gy*page.height/grid_side;
        const auto y1=std::max(y0+1,(gy+1)*page.height/grid_side);
        for(std::size_t gx=0;gx<grid_side;++gx){
            const auto x0=gx*page.width/grid_side;
            const auto x1=std::max(x0+1,(gx+1)*page.width/grid_side);
            std::array<std::uint64_t,4> sums{};
            std::array<double,3> white{};
            for(auto y=y0;y<y1;++y)for(auto x=x0;x<x1;++x){
                const auto p=pixel_at(page.rgba16le,y*page.width+x);
                sums[0]+=static_cast<std::uint64_t>(p.r)*p.a;
                sums[1]+=static_cast<std::uint64_t>(p.g)*p.a;
                sums[2]+=static_cast<std::uint64_t>(p.b)*p.a;
                sums[3]+=static_cast<std::uint64_t>(p.a)*65535u;
                const std::array<unsigned,3> rgb{p.r,p.g,p.b};
                for(unsigned c=0;c<3;++c)white[c]+=page.color==FrameColor::native?
                    (static_cast<double>(rgb[c])*p.a+65535.*(65535u-p.a))/(65535.*65535.):
                    color::composite_srgb(rgb[c]/65535.,p.a/65535.);
            }
            const auto scale=65535.*65535.*static_cast<double>((y1-y0)*(x1-x0));
            for(std::size_t c=0;c<4;++c)
                result.grid[(gy*grid_side+gx)*4+c]=static_cast<double>(sums[c])/scale;
            for(unsigned c=0;c<3;++c)result.white_grid.values[(gy*grid_side+gx)*3+c]=
                static_cast<float>(std::clamp(white[c]/static_cast<double>((y1-y0)*(x1-x0)),0.,1.));
        }
    }
    if(stop.stop_requested())throw Cancelled{};
    std::vector<std::byte> stable(page.rgba16le.begin(),page.rgba16le.end());
    result.rgba_sha256=sha256_bytes(stable);
    return result;
}

// Ordered decoded review-raster identity, not source bytes or native metadata
// equivalence. Canonicalize rational timing without floating point.
inline std::string sequence_review_digest(const SequenceObservation& obs){
    if(obs.frames.empty()||obs.frames.size()!=obs.summary.frames||obs.frames.size()>Limits{}.max_frames)
        throw std::invalid_argument("Incomplete sequence digest");
    std::string data="sequence-review-v2:"+std::to_string(static_cast<unsigned>(obs.summary.kind))+":"+
        std::to_string(static_cast<unsigned>(obs.summary.repeat))+":"+std::to_string(obs.summary.repeat_count)+":";
    for(const auto& f:obs.frames){
        if(f.rgba_sha256.size()!=64||!f.width||!f.height)throw std::invalid_argument("Invalid sequence frame digest");
        const auto gcd=std::gcd(f.duration.numerator,f.duration.denominator);
        const auto n=gcd?f.duration.numerator/gcd:0u,d=gcd?f.duration.denominator/gcd:0u;
        data+=std::to_string(f.width)+":"+std::to_string(f.height)+":"+std::to_string(n)+":"+std::to_string(d)+":"+(f.color==FrameColor::native?"native:":"managed:")+f.rgba_sha256+";";
    }
    return sha256_bytes(std::as_writable_bytes(std::span(data)));
}
inline double frame_similarity(const FrameEvidence& a,const FrameEvidence& b) {
    if(!a.width||!a.height||!b.width||!b.height)
        throw std::invalid_argument("Invalid sequence comparison geometry");
    const auto ratio=(static_cast<double>(a.width)*b.height)/(static_cast<double>(a.height)*b.width);
    if(ratio<.8||ratio>1.25)return 0.;
    double error=0;
    for(std::size_t i=0;i<a.grid.size();++i){
        if(!std::isfinite(a.grid[i])||!std::isfinite(b.grid[i])||
            a.grid[i]<0||a.grid[i]>1||b.grid[i]<0||b.grid[i]>1)
            throw std::invalid_argument("Invalid sequence descriptor");
        const auto d=a.grid[i]-b.grid[i];error+=d*d;
    }
    return std::clamp(1.-std::sqrt(error/static_cast<double>(a.grid.size())),0.,1.);
}

inline bool same_duration(Duration a,Duration b) {
    if(!a.denominator||!b.denominator)return a.denominator==b.denominator&&a.numerator==b.numerator;
    return static_cast<std::uint64_t>(a.numerator)*b.denominator==
           static_cast<std::uint64_t>(b.numerator)*a.denominator;
}

struct SequenceMatch {
    double visual_similarity{},duration_similarity{},coverage{};
    bool exact_decoded_frames{},same_repeat_model{},comparable{};
    bool full_review_match()const noexcept{return comparable&&exact_decoded_frames&&same_repeat_model&&coverage==1.;}
};

// Full ordered coverage, not best-subclip matching. Animation frames are
// compared on overlapping display intervals, so a re-encoded split frame
// can match the original. Zero-duration frames remain part of exact evidence.
// Independent pages are compared by index; missing pages count against
// coverage. Scores are descriptive and never authorize deletion.
inline SequenceMatch compare_sequences(const SequenceObservation& a,const SequenceObservation& b,
    std::stop_token stop={}) {
    SequenceMatch result;
    const auto valid=[](const SequenceObservation& x){
        if(x.frames.empty()||x.frames.size()!=x.summary.frames||x.frames.size()>Limits{}.max_frames)
            throw std::invalid_argument("Incomplete sequence comparison input");
        if(x.summary.kind!=Kind::animation&&x.summary.kind!=Kind::pages)
            throw std::invalid_argument("Unknown sequence comparison kind");
        for(const auto& f:x.frames){
            if(!f.width||!f.height||f.rgba_sha256.size()!=64||
                (x.summary.kind==Kind::animation&&(!f.duration.denominator||
                    f.width!=x.summary.width||f.height!=x.summary.height))||
                (x.summary.kind==Kind::pages&&(f.duration.numerator||f.duration.denominator)))
                throw std::invalid_argument("Invalid sequence comparison frame");
        }
    };
    valid(a);valid(b);
    if(a.summary.kind!=b.summary.kind)return result;
    result.comparable=true;
    result.same_repeat_model=a.summary.repeat==b.summary.repeat&&
        a.summary.repeat_count==b.summary.repeat_count;
    result.exact_decoded_frames=a.frames.size()==b.frames.size();
    const auto n=std::min(a.frames.size(),b.frames.size());
    for(std::size_t i=0;i<n;++i){
        if(stop.stop_requested())throw Cancelled{};
        const auto& l=a.frames[i];const auto& r=b.frames[i];
        if(l.width!=r.width||l.height!=r.height||(l.color==FrameColor::native)!=(r.color==FrameColor::native)||l.rgba_sha256!=r.rgba_sha256||
           !same_duration(l.duration,r.duration))result.exact_decoded_frames=false;
    }
    if(a.summary.kind==Kind::pages){
        double sum=0;
        for(std::size_t i=0;i<n;++i)sum+=frame_similarity(a.frames[i],b.frames[i]);
        const auto total=static_cast<double>(std::max(a.frames.size(),b.frames.size()));
        result.coverage=static_cast<double>(n)/total;
        result.visual_similarity=sum/total;
        return result;
    }
    const auto seconds=[](Duration d){
        return static_cast<long double>(d.numerator)/d.denominator;
    };
    const auto total_time=[&](const SequenceObservation& v){
        long double t=0;for(const auto& f:v.frames)t+=seconds(f.duration);return t;
    };
    const auto ta=total_time(a),tb=total_time(b),longest=std::max(ta,tb);
    if(longest==0){
        // No display interval exists; use ordered frame comparison only.
        double sum=0;for(std::size_t i=0;i<n;++i)sum+=frame_similarity(a.frames[i],b.frames[i]);
        const auto total=static_cast<double>(std::max(a.frames.size(),b.frames.size()));
        result.coverage=static_cast<double>(n)/total;
        result.visual_similarity=sum/total;result.duration_similarity=1.;
        return result;
    }
    result.duration_similarity=static_cast<double>(std::min(ta,tb)/longest);
    result.coverage=result.duration_similarity;
    std::size_t i=0,j=0;
    auto left=seconds(a.frames.front().duration),right=seconds(b.frames.front().duration);
    long double similarity=0;
    while(i<a.frames.size()&&j<b.frames.size()){
        if(stop.stop_requested())throw Cancelled{};
        if(left<=0){if(++i<a.frames.size())left=seconds(a.frames[i].duration);continue;}
        if(right<=0){if(++j<b.frames.size())right=seconds(b.frames[j].duration);continue;}
        const auto overlap=std::min(left,right);
        similarity+=overlap*frame_similarity(a.frames[i],b.frames[j]);
        left-=overlap;right-=overlap;
    }
    result.visual_similarity=std::clamp(static_cast<double>(similarity/longest),0.,1.);
    return result;
}

[[nodiscard]] SequenceObservation observe_sequence(const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,std::stop_token stop={},
    WorkerLimits worker_limits={256*1024*1024,120000,WorkerIsolation::app_container},
    const std::function<void(const PageView&)>& visitor={},bool managed=false);
} // namespace media::sequence
