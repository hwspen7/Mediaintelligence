#pragma once
#include "image_processing/image_intelligence.hpp"
#include "image_processing/image_preprocess.hpp"
#include "image_processing/image_route.hpp"
#include "image_processing/image_sequence_analysis.hpp"
#include <optional>

namespace media {
inline std::vector<std::byte> project_sequence_frame(const sequence::PageView& page,std::stop_token stop={}){
    const auto count=sequence::pixels(page.width,page.height,sequence::Limits{});
    if(count>bmp_ipc_limit/8||page.rgba16le.size()!=count*8)
        throw std::runtime_error("Invalid sequence frame extent");
    std::vector<std::byte> rgb(count*3);
    for(std::size_t i=0;i<count;++i){
        if(i%page.width==0&&stop.stop_requested())throw Cancelled{};
        const auto p=sequence::pixel_at(page.rgba16le,i);
        const std::array<std::uint16_t,3> color{p.r,p.g,p.b};
        for(unsigned c=0;c<3;++c){
            const auto value=page.color==sequence::FrameColor::native?(static_cast<double>(color[c])*p.a+65535.*(65535u-p.a))/(65535.*65535.):media::color::composite_srgb(color[c]/65535.,p.a/65535.);
            rgb[i*3+c]=static_cast<std::byte>(static_cast<unsigned>(std::lround(value*255.)));
        }
    }
    return rgb;
}
inline std::vector<float> sequence_embedding_input(const sequence::PageView& page,std::stop_token stop={}){
    const auto count=sequence::pixels(page.width,page.height,sequence::Limits{});
    if(count>bmp_ipc_limit/8||page.rgba16le.size()!=count*8)
        throw std::runtime_error("Invalid native sequence frame extent");
    NativeEmbeddingBuilder builder(page.width,page.height);
    for(unsigned y=0;y<page.height;++y){
        if(stop.stop_requested())throw Cancelled{};
        for(unsigned x=0;x<page.width;++x){
            const auto p=sequence::pixel_at(page.rgba16le,static_cast<std::size_t>(y)*page.width+x);
            const auto color=[&](unsigned v){return page.color==sequence::FrameColor::native?(static_cast<double>(v)*p.a+65535.*(65535u-p.a))/(65535.*65535.):media::color::composite_srgb(v/65535.,p.a/65535.);};
            builder.append(x,y,{color(p.r),color(p.g),color(p.b)});
        }
    }
    return builder.finish();
}
inline std::vector<double> sequence_precise_rgb(const sequence::PageView& page,std::stop_token stop={}){
    const auto count=sequence::pixels(page.width,page.height,sequence::Limits{});
    if(count>bmp_ipc_limit/8||page.rgba16le.size()!=count*8)
        throw std::runtime_error("Invalid sequence precision extent");
    std::vector<double> result(count*3);
    for(std::size_t i=0;i<count;++i){
        if(i%page.width==0&&stop.stop_requested())throw Cancelled{};
        const auto p=sequence::pixel_at(page.rgba16le,i);
        const std::array<unsigned,3> color{p.r,p.g,p.b};
        for(unsigned c=0;c<3;++c)result[i*3+c]=page.color==sequence::FrameColor::native?(static_cast<double>(color[c])*p.a+65535.*(65535u-p.a))/(65535.*65535.):media::color::composite_srgb(color[c]/65535.,p.a/65535.);
    }
    return result;
}
using ReviewFrameVisitor=std::function<void(RgbView,std::size_t,const std::string&)>;
// The single-image path and sequence path share the same consumer contract.
// Only a decode failure before a callback permits sequence fallback. Consumer,
// cancellation and allocation failures must never be reinterpreted as formats.
// All observations remain provisional until the full source has been verified.
inline std::optional<sequence::SequenceObservation> visit_review_frames(
    const std::filesystem::path& workspace,const std::filesystem::path& source,
    const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const ReviewFrameVisitor& visitor,std::stop_token stop={},WorkerLimits limits={}){
    if(!visitor)throw std::invalid_argument("Review frame visitor required");
    const auto* format=image_format_for_path(source);
    if(!format)throw std::invalid_argument("Unknown image format");
    const auto route=image_route(format->extension,professional_raw_available);
    bool entered=false;
    if(route.still!=ImageRoute::sequence){
        try{
            visit_image_pixels(workspace,source,worker,artifact,
                [&](RgbView image,const std::string& sha,const std::string&){
                    entered=true;visitor(image,0,sha);
                },stop,limits,false,true);
            return std::nullopt;
        }catch(const Cancelled&){throw;}
        catch(const std::bad_alloc&){throw;}
        catch(const std::exception&){
            if(entered||stop.stop_requested()||!route.sequence_capable||
                limits.isolation!=WorkerIsolation::app_container)throw;
        }
    }
    if(!route.sequence_capable||limits.isolation!=WorkerIsolation::app_container)
        throw std::runtime_error("Complete sequence worker unavailable");
    const auto before=fingerprint(source,stop);
    auto observation=sequence::observe_sequence(workspace,source,worker,artifact,stop,limits,
        [&](const sequence::PageView& page){
            auto rgb=project_sequence_frame(page,stop);
            const auto tensor=sequence_embedding_input(page,stop);
            const auto precise=sequence_precise_rgb(page,stop);
            visitor({page.width,page.height,rgb,"rgba16_white_review_rgb8",tensor,precise},page.index,before.sha256);
        },true);
    if(observation.source_sha256!=before.sha256||!audit_unchanged(source,before,stop))
        throw std::runtime_error("Sequence review identity mismatch");
    return observation;
}
}
