#include "image_processing/image_intelligence.hpp"
#include "system_security/private_workspace.hpp"
#include "similarity_search/workspace_index.hpp"
#include "execution_runtime/resource_budget.hpp"
#include "storage_engine/image_format_registry.hpp"
#include "image_processing/native_tiff_ipc.hpp"
#include "image_processing/image_route.hpp"
#include "professional_media/typed_rgb_projection.hpp"
#include "image_processing/image_preprocess.hpp"
#include <memory>
#include "professional_media/exr_rgb_projection.hpp"
#include <cstring>
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace media {
namespace {
constexpr std::size_t signature_dimensions=1+6*visual_dimensions;
ResourceBudget& image_buffers(){static ResourceBudget budget(256ull*1024*1024);return budget;}
#ifdef _WIN32
ResourceBudget& precise_buffers(){static ResourceBudget budget(2ull*1024*1024*1024);return budget;}
#endif
FeatureKey key_for(unsigned w,unsigned h,bool precise){
    std::string profile=precise?"media-intelligence-f64-review-area-grid-8-six-regions":"media-intelligence-rgb8-area-grid-8-six-regions";
    return {sha256_bytes(std::as_writable_bytes(std::span(profile))),
        "rgb8-grid-"+std::to_string(w)+"-"+std::to_string(h),signature_dimensions};
}
std::vector<float> flatten(const ImageSignature& signature){
    std::vector<float> values;
    values.reserve(signature_dimensions);
    values.push_back(1); // Distinguish a valid black image from an invalid zero feature.
    for(const auto& region:signature.regions)
        values.insert(values.end(),region.values.begin(),region.values.end());
    return values;
}
ImageSignature expand(std::span<const float> values,unsigned w,unsigned h){
    if(values.size()!=signature_dimensions||values[0]!=1)
        throw std::runtime_error("Invalid cached image signature");
    ImageSignature result;
    for(std::size_t i=0;i<result.regions.size();++i){
        auto& region=result.regions[i];
        region.width=i?std::max(1u,w/2):w;
        region.height=i?std::max(1u,h/2):h;
        const auto samples=values.subspan(1+i*visual_dimensions,visual_dimensions);
        for(float sample:samples)if(!std::isfinite(sample)||sample<0||sample>1)
            throw std::runtime_error("Invalid cached visual sample");
        std::copy(samples.begin(),samples.end(),region.values.begin());
    }
    return result;
}
}
void visit_image_pixels(const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,const ImagePixelVisitor& visitor,std::stop_token stop,WorkerLimits limits,bool color_managed,bool analysis_color){
    if(color_managed&&limits.isolation!=WorkerIsolation::app_container)throw std::invalid_argument("Managed decode requires AppContainer");
    if(!visitor)throw std::invalid_argument("Image pixel visitor required");
    if(stop.stop_requested())throw Cancelled{};
    const auto* format=image_format_for_path(source);
#ifndef _WIN32
    static_cast<void>(analysis_color);
#endif
#ifdef _WIN32
    if(!format||image_route(format->extension,professional_raw_available).still==ImageRoute::unavailable)
#else
    if(!format||format->extension!=u8".bmp")
#endif
        throw std::invalid_argument("Image extension has no native RGB8 decoder; discovery does not imply decoding");
    const auto layout=open_workspace_layout(workspace);
    FileReader reader(source);
    const auto before=reader.identity();
#ifdef _WIN32
    const auto route=image_route(format->extension,professional_raw_available);
    const bool professional_still=route.typed_codec==14;
    const auto ext=format->extension;
    const bool managed_wic=color_managed&&(ext==u8".png"||ext==u8".jpg"||ext==u8".jpeg"||ext==u8".tif"||ext==u8".tiff");
    const bool raw_projection=route.typed_codec==15;
    const bool extended_projection=route.typed_codec==21;
    const bool auto_wic=analysis_color&&limits.isolation==WorkerIsolation::app_container&&
        (ext==u8".png"||ext==u8".jpg"||ext==u8".jpeg"||ext==u8".jpe"||ext==u8".jfif");
    const bool auto_professional=analysis_color&&professional_still&&limits.isolation==WorkerIsolation::app_container;
    const bool auto_webp=analysis_color&&ext==u8".webp"&&limits.isolation==WorkerIsolation::app_container;
    const bool managed_transport=managed_wic||auto_wic||auto_webp||auto_professional||(color_managed&&professional_still);
    if(!color_managed&&route.still==ImageRoute::typed&&limits.isolation!=WorkerIsolation::app_container){
        // Retain the existing low-depth PNG compatibility path, but do not
        // silently send an explicitly high-precision image through RGB8.
        if(ext!=u8".png")throw std::runtime_error("Typed image analysis requires isolated native transport");
        FileReader header_reader(source);
        std::array<std::byte,25> header{};
        std::size_t got=0;
        while(got<header.size()){
            const auto n=header_reader.read(std::span(header).subspan(got));
            if(!n)break;
            got+=n;
        }
        if(header_reader.identity()!=before||got!=header.size()||
            header[0]!=std::byte{0x89}||header[1]!=std::byte{'P'}||header[2]!=std::byte{'N'}||
            header[3]!=std::byte{'G'}||std::to_integer<unsigned>(header[24])>8)
            throw std::runtime_error("PNG high precision or invalid header requires isolated native transport");
    }
    if((!color_managed||professional_still||managed_wic)&&limits.isolation==WorkerIsolation::app_container&&
        (route.still==ImageRoute::typed||route.still==ImageRoute::scanlines)){
        // The caller's process-memory ceiling is not silently increased.
        // Bound concurrent high-memory worker reservations across callers.
        static ResourceBudget worker_budget(large_still_worker_memory);
        auto worker_lease=worker_budget.acquire_now(limits.memory_bytes);
        const auto codec=managed_wic?17u:auto_wic?18u:auto_webp?20u:(auto_professional||color_managed)?19u:route.typed_codec;
        if(worker.empty()||artifact.sha256.empty())throw std::invalid_argument("Trusted decoder worker required");
        const auto source_evidence=fingerprint(source,stop);
        if(source_evidence.identity!=before)throw std::runtime_error("Image changed before streaming");
        ResourceBudget::Lease lease;
        DecodedImage streamed;
        std::unique_ptr<NativeEmbeddingBuilder> embedding;
        ResourceBudget::Lease precise_lease;
        std::vector<double> precise;
        AlphaEvidence alpha;
        std::uint64_t covered=0;
        std::string_view domain=color_managed?"icc_managed_srgb8_white":raw_projection?"raw_demosaiced_review_rgb8":"native_rgb8";
        const auto pages=native_tiff::visit_in_worker(worker,artifact,layout.temporary,source,
            [&](const native_tiff::BlockView& block){
                const auto& p=block.page;const auto& r=block.region;
                const auto [w,h]=projected_dimensions(p);
                if(p.index||!valid_analysis_geometry(w,h))
                    throw std::runtime_error("Single image projection requires one complete bounded page");
                if(!covered){
                    const auto bytes=static_cast<std::size_t>(w)*h*3;
                    lease=image_buffers().acquire_now(bytes+16u*1024u*1024u);
                    streamed.dimensions={w,h,bytes};streamed.rgb.resize(bytes);
                    if(route.still==ImageRoute::typed||managed_transport){
                        domain=extended_projection?"extended_decoded_rgba16_unmanaged_review":raw_projection?"raw_demosaiced_rgb16_review":professional_still?
                            (p.sample_format==3?"decoded_rgba_float32_review":"decoded_rgba16_review"):
                            route.typed_codec==16&&p.bits==8?"native_rgb8":
                            p.sample_format==3?"floating_linear_review_rgb8":"integer_sample_space_rgb8";
                        if(managed_transport){
                            switch(p.color_domain){
                            case native_tiff::ColorDomain::icc_srgb:domain="icc_srgb_prequantization";break;
                            case native_tiff::ColorDomain::nclx_sdr:domain="nclx_sdr_srgb_prequantization";break;
                            case native_tiff::ColorDomain::nclx_pq:domain="nclx_pq_sdr_review_prequantization";break;
                            case native_tiff::ColorDomain::nclx_hlg:domain="nclx_hlg_sdr_review_prequantization";break;
                            case native_tiff::ColorDomain::exif_srgb:domain="exif_srgb_prequantization";break;
                            case native_tiff::ColorDomain::assumed_srgb:domain="assumed_srgb_prequantization";break;
                            case native_tiff::ColorDomain::native:
                                if(color_managed||!auto_professional||p.sample_format!=3)
                                    throw std::runtime_error("Expected explicit managed color transport");
                                domain="unmanaged_jxl_float_review";break;
                            }
                        }else if(p.color_domain!=native_tiff::ColorDomain::native)
                            throw std::runtime_error("Unexpected managed color domain");
                        if(p.bits>8||p.sample_format!=1||p.extra_count){
                            precise_lease=precise_buffers().acquire_now(bytes*sizeof(double)+4u*1024u*1024u);
                            precise.resize(bytes);
                            embedding=std::make_unique<NativeEmbeddingBuilder>(w,h);
                        }
                    }
                }
                if(streamed.dimensions.width!=w||streamed.dimensions.height!=h)
                    throw std::runtime_error("Streamed RGB geometry changed");
                if(route.still==ImageRoute::scanlines&&!managed_transport){
                    if(p.channels!=3||p.bits!=8||p.sample_format!=1||p.photometric!=2||p.orientation!=1||
                        p.extra_count||r.x||r.width!=p.width||r.y*p.width!=covered)
                        throw std::runtime_error("Unexpected scanline sample layout");
                    std::memcpy(streamed.rgb.data()+static_cast<std::size_t>(covered)*3,
                        block.samples.data(),block.samples.size());
                }else if(embedding){
                    visit_typed_colors(block,[&](unsigned x,unsigned y,const std::array<double,3>& color,double a){
                        if(p.extra_count&&std::any_of(p.extra.begin(),p.extra.begin()+p.extra_count,[](auto v){return v==1||v==2;})){
                            ++alpha.pixels;alpha.sum+=a;
                            if(a==0)++alpha.transparent;else if(a==1)++alpha.opaque;else ++alpha.partial;
                        }
                        embedding->append(x,y,color);
                        const auto i=(static_cast<std::size_t>(y)*w+x)*3;
                        for(unsigned c=0;c<3;++c){
                            precise[i+c]=color[c];
                            streamed.rgb[i+c]=review_quantize(color[c]);
                        }
                    });
                }else project_typed_block(block,streamed.rgb);
                covered+=static_cast<std::uint64_t>(r.width)*r.height;
            },limits,stop,codec);
        if(pages!=1||!covered||covered!=static_cast<std::uint64_t>(streamed.dimensions.width)*streamed.dimensions.height||
            reader.identity()!=before||!audit_unchanged(source,source_evidence,stop))
            throw std::runtime_error("Incomplete or changed streamed RGB source");
        const auto pixel_digest=precise.empty()?sha256_bytes(streamed.rgb):sha256_bytes(std::as_writable_bytes(std::span(precise)));
        const auto tensor=embedding?embedding->finish():std::vector<float>{};
        visitor({streamed.dimensions.width,streamed.dimensions.height,streamed.rgb,domain,tensor,precise,alpha},source_evidence.sha256,pixel_digest);
        if(stop.stop_requested())throw Cancelled{};
        if(reader.identity()!=before)throw std::runtime_error("Image changed during feature extraction");
        return;
    }
    if(route.still==ImageRoute::exr&&!color_managed&&limits.isolation==WorkerIsolation::app_container){
        const auto evidence=fingerprint(source,stop);
        if(evidence.identity!=before)throw std::runtime_error("EXR source identity changed");
        auto lease=image_buffers().acquire_now(image_buffers().capacity());
        auto precise_lease=precise_buffers().acquire_now(precise_buffers().capacity());
        ExrRgbProjection projection(true);
        std::vector<double> precise;
        const auto summary=native_exr::visit_in_worker(worker,artifact,layout.temporary,source,
            [&](const native_exr::Block& block){projection.accept(block);},limits,stop);
        auto image=projection.finish(summary,&precise);
        if(!audit_unchanged(source,evidence,stop)||reader.identity()!=before)
            throw std::runtime_error("EXR source changed");
        visitor({image.dimensions.width,image.dimensions.height,image.rgb,"exr_linear_prequantization_review",{},precise},
            evidence.sha256,sha256_bytes(std::as_writable_bytes(std::span(precise))));
        if(stop.stop_requested())throw Cancelled{};
        if(reader.identity()!=before)throw std::runtime_error("EXR source changed during analysis");
        return;
    }
    if(route.still==ImageRoute::sequence||route.still==ImageRoute::exr)
        throw std::runtime_error("Image requires a complete sequence or EXR channel observation");
#endif
    if(!before.size||before.size>bmp_ipc_limit)
        throw std::invalid_argument("Image source exceeds bounded decode policy");
    // Cooperative charge for source, mappings and result copy. Decoder
    // library internal allocations are not represented by this budget.
    auto lease=image_buffers().acquire_now(static_cast<std::size_t>(before.size)*2+2*bmp_ipc_limit);
    std::vector<std::byte> encoded(static_cast<std::size_t>(before.size));
    std::size_t offset{};
    while(offset<encoded.size()){
        if(stop.stop_requested())throw Cancelled{};
        const auto n=reader.read(std::span(encoded).subspan(offset));
        if(!n)throw std::runtime_error("Incomplete image read");
        offset+=n;
    }
    if(reader.identity()!=before)throw std::runtime_error("Image changed during read");
    const auto source_digest=sha256_bytes(encoded);
    DecodedImage image;
#ifdef _WIN32
    if(worker.empty()||artifact.sha256.empty())throw std::invalid_argument("Trusted decoder worker required");
    const bool raw=professional_raw_available&&professional_raw_extension(format->extension);
    image=decode_bmp_in_worker(worker,artifact,layout.temporary,encoded,bmp_ipc_limit,limits,stop,color_managed,raw);
#else
    if(limits.isolation!=WorkerIsolation::restricted_token)throw std::invalid_argument("AppContainer requires Windows");
    if(!worker.empty()||!artifact.sha256.empty())throw std::invalid_argument("External decoder unsupported on this platform");
    image.rgb.resize(bmp_ipc_limit);
    image.dimensions=decode_bmp_rgb(encoded,image.rgb);
    image.rgb.resize(image.dimensions.bytes);
#endif
    if(stop.stop_requested())throw Cancelled{};
    if(reader.identity()!=before)throw std::runtime_error("Image changed during decoding");
    // Cache keyed by actual decoded pixel bytes and geometry. Codec updates
    // cannot reuse a feature for a different decoded image.
    const auto pixel_digest=sha256_bytes(image.rgb);
    visitor({image.dimensions.width,image.dimensions.height,image.rgb,
        color_managed?"icc_managed_srgb8_white":professional_raw_extension(format->extension)?"raw_demosaiced_review_rgb8":"native_rgb8"},source_digest,pixel_digest);
    if(stop.stop_requested())throw Cancelled{};
    if(reader.identity()!=before)throw std::runtime_error("Image changed during feature extraction");
}
ImageObservation observe_image(const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,std::stop_token stop,WorkerLimits limits){
    ImageObservation observation;
    const auto layout=open_workspace_layout(workspace);
    const auto settings=load_workspace_settings(workspace).value;
    visit_image_pixels(workspace,source,worker,artifact,[&](RgbView view,const std::string& source_digest,const std::string& pixel_digest){
    observation.source_sha256=source_digest;
    const auto key=key_for(view.width,view.height,!view.precise_rgb.empty());
    FingerprintCache cache(layout.cache/"visual.sqlite",DatabaseOpenPolicy::trusted_shared);
    static_cast<void>(cache.set_database_page_limit(settings.database_pages));
    if(auto cached=cache.load_feature(pixel_digest,key)){
        observation.signature=expand(*cached,view.width,view.height);
        observation.feature_cache_hit=true;
    }else{
        observation.signature=describe_image(view,stop);
        const std::array records{FeatureRecord{pixel_digest,flatten(observation.signature)}};
        cache.store_features(key,records,64ull*1024*1024,stop);
    }
    },stop,limits,false,true);
    return observation;
}
}
