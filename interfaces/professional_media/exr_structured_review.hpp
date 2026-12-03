#pragma once
#include "professional_media/exr_rgb_projection.hpp"
#include "storage_engine/image_format_registry.hpp"
#include <compare>
#include <optional>
#include "system_security/private_workspace.hpp"
#include "execution_runtime/resource_budget.hpp"
#include <map>
#include <numeric>
#include <tuple>
#include <memory>

namespace media {
struct ExrChannelKey {
    unsigned part{},level_x{},level_y{},channel{};
    auto operator<=>(const ExrChannelKey&)const=default;
};
struct ExrChannelReview {
    std::string name;
    unsigned type{},storage{},x_sampling{},y_sampling{};
    std::uint64_t samples{},finite{},nan{},positive_infinity{},negative_infinity{},bytes{},blocks{};
    double minimum{},maximum{},mean{},m2{};
    void append(double x){
        ++samples;
        if(std::isnan(x)){++nan;return;}
        if(std::isinf(x)){if(x>0)++positive_infinity;else ++negative_infinity;return;}
        if(!finite)minimum=maximum=x;
        else{minimum=std::min(minimum,x);maximum=std::max(maximum,x);}
        ++finite;const auto delta=x-mean;
        mean+=delta/static_cast<double>(finite);m2+=delta*(x-mean);
    }
    double variance()const{return finite?std::max(0.,m2/static_cast<double>(finite)):0.;}
};
struct ExrPartReview {
    unsigned part{},storage{};
    bool projected{};
    std::string projection_reason;
    bool has_chromaticities{};
    std::array<float,8> chromaticities{};
};
struct ExrStructuredReview {
    native_exr::Summary summary{};
    std::string source_sha256,native_layout_sha256;
    std::map<ExrChannelKey,ExrChannelReview> channels;
    std::vector<ExrPartReview> parts;
};
inline bool is_exr_source(const std::filesystem::path& source){
    const auto* f=image_format_for_path(source);return f&&f->extension==u8".exr";
}
using ExrPartVisitor=std::function<void(unsigned,RgbView)>;
inline double exr_sample(const native_exr::Block& b,std::size_t i){
    native_tiff::Page p{};p.bits=b.type==1?16u:32u;
    p.sample_format=b.type==0||b.type==native_exr::counts_type?1u:3u;p.little_endian=true;
    const auto stride=native_exr::bytes_per_sample(b.type);
    return native_tiff::sample_value(b.data.subspan(i*stride,stride),p);
}
// Point-sample RGBA compositing only. Volume samples (ZBack), ambiguous
// color layers, nonfinite colors or missing depth do not receive a display
// projection. All their native samples still participate in native analysis.
class DeepPointProjection {
    native_exr::Chunk chunk_{};
    std::vector<std::uint32_t> counts_;
    std::array<std::vector<double>,6> channels_;
    bool active_{},volume_{};
    std::array<bool,6> present_{};
    static unsigned slot(std::string_view name){
        if(name=="R")return 0;
        if(name=="G")return 1;
        if(name=="B")return 2;
        if(name=="Y")return 3;
        if(name=="A")return 4;
        if(name=="Z")return 5;
        return 6;
    }
public:
    void flush(ExrRgbProjection& out){
        if(!active_)return;
        const auto n=counts_.size();
        std::uint64_t total=0;for(auto c:counts_)total+=c;
        const auto has=[&](unsigned k){return present_[k]&&channels_[k].size()==total;};
        const bool rgb=has(0)&&has(1)&&has(2),gray=has(3)&&!present_[0]&&!present_[1]&&!present_[2];
        if(volume_||!has(4)||!has(5)||(!rgb&&!gray))
            throw std::runtime_error("Deep display requires point RGB/Y, alpha and depth channels");
        std::array<std::vector<float>,4> flat;
        for(auto& c:flat)c.resize(n);
        std::size_t offset=0;
        std::vector<std::size_t> order;
        for(std::size_t i=0;i<n;++i){
            const auto count=counts_[i];
            order.resize(count);std::iota(order.begin(),order.end(),offset);
            for(auto j:order)if(!std::isfinite(channels_[5][j]))throw std::runtime_error("Nonfinite deep depth");
            std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return channels_[5][a]<channels_[5][b];});
            std::array<double,3> color{};double remaining=1.;
            for(auto j:order){
                const auto a=channels_[4][j];
                if(!std::isfinite(a)||a<0||a>1)throw std::runtime_error("Invalid deep alpha");
                for(unsigned c=0;c<3;++c){
                    const auto v=channels_[gray?3u:c][j];
                    if(!std::isfinite(v))throw std::runtime_error("Nonfinite deep color");
                    color[c]+=remaining*v;
                }
                remaining*=1.-a;
            }
            for(unsigned c=0;c<3;++c){
                if(std::abs(color[c])>std::numeric_limits<float>::max())throw std::runtime_error("Deep projection overflow");
                flat[c][i]=static_cast<float>(color[c]);
            }
            flat[3][i]=static_cast<float>(1.-remaining);offset+=count;
        }
        auto c=chunk_;c.part=0;c.storage=c.storage==2?0u:1u;c.channels=4;
        constexpr std::array<std::string_view,4> names{"R","G","B","A"};
        for(unsigned i=0;i<4;++i)
            out.accept({c,i,2,1,1,c.width,c.height,static_cast<unsigned>(n),names[i],std::as_bytes(std::span(flat[i]))});
        active_=false;counts_.clear();for(auto& v:channels_)v.clear();volume_=false;present_.fill(false);
    }
    void accept(const native_exr::Block& b,ExrRgbProjection& out){
        if(!active_||b.chunk!=chunk_){flush(out);chunk_=b.chunk;active_=true;}
        if(b.channel==native_exr::count_channel){
            if(b.samples>1048576)throw std::runtime_error("Deep display pixel budget");
            counts_.resize(b.samples);
            for(std::size_t i=0;i<counts_.size();++i)counts_[i]=wire_read(b.data,i*4);
            return;
        }
        if(b.name=="ZBack"){volume_=true;return;}
        const auto k=slot(b.name);if(k>=channels_.size())return;
        if(b.samples>1048576)throw std::runtime_error("Deep display sample budget");
        present_[k]=true;auto& dest=channels_[k];dest.resize(b.samples);
        for(std::size_t i=0;i<dest.size();++i)dest[i]=exr_sample(b,i);
    }
};
class ExrStructuredBuilder {
    ExrStructuredReview result_;
    std::string chain_=std::string(64,'0');
    std::unique_ptr<ExrRgbProjection> projection_;
    DeepPointProjection deep_;
    bool display_requested_;
    std::uint64_t records_{};
    void disable(std::string reason){
        projection_.reset();deep_=DeepPointProjection{};
        result_.parts.back().projection_reason=std::move(reason);
    }
    void finish_part(const ExrPartVisitor& visitor){
        if(!projection_)return;
        std::optional<DecodedImage> image;
        std::vector<double> precise;
        try{
            deep_.flush(*projection_);
            image=projection_->finish({1,0,0},&precise);
        }catch(const std::runtime_error& e){disable(e.what());return;}
        auto& p=result_.parts.back();p.projected=true;
        p.projection_reason=p.storage>=2?"deep_point_rgba_white_review":"flat_linear_rgb_white_review";
        // Consumer errors must propagate, not be mistaken for unsupported display.
        visitor(p.part,{image->dimensions.width,image->dimensions.height,image->rgb,p.has_chromaticities?"exr_chromaticities_bt709_review":"exr_assumed_bt709_review",{},precise});
        projection_.reset();
    }
public:
    explicit ExrStructuredBuilder(bool display):display_requested_(display){}
    void accept(const native_exr::Block& b,const ExrPartVisitor& visitor={},std::stop_token stop={}){
        if(stop.stop_requested())throw Cancelled{};
        const auto& c=b.chunk;
        if(result_.parts.empty()||result_.parts.back().part!=c.part){
            finish_part(visitor);
            if(c.part!=result_.parts.size())throw std::runtime_error("EXR part order");
            result_.parts.push_back({c.part,c.storage,false,"not_requested",c.has_chromaticities,c.chromaticities});
            if(display_requested_)projection_=std::make_unique<ExrRgbProjection>(true);
            deep_=DeepPointProjection{};
        }
        // Digest the complete native block header, channel name and sample
        // bytes. This is equality of the decoded block layout, not equality
        // across different tile layouts or all EXR header metadata.
        std::vector<std::byte> encoded(native_exr::header_bytes+b.name.size()+b.data.size());
        static_cast<void>(native_exr::write_block(encoded,b));
        const auto block_digest=sha256_bytes(encoded);
        auto joined=chain_+block_digest;chain_=sha256_bytes(std::as_writable_bytes(std::span(joined)));
        ++records_;
        const ExrChannelKey key{c.part,c.level_x,c.level_y,b.channel};
        if(result_.channels.size()>=65536&&!result_.channels.contains(key))
            throw std::runtime_error("EXR channel-level evidence budget");
        auto [it,created]=result_.channels.try_emplace(key);
        auto& s=it->second;
        if(created){s.name=b.name;s.type=b.type;s.storage=c.storage;s.x_sampling=b.x_sampling;s.y_sampling=b.y_sampling;}
        else if(s.name!=b.name||s.type!=b.type||s.storage!=c.storage||s.x_sampling!=b.x_sampling||s.y_sampling!=b.y_sampling)
            throw std::runtime_error("EXR channel-level layout changed");
        ++s.blocks;s.bytes+=b.data.size();
        for(std::size_t i=0;i<b.samples;++i){if(i%4096==0&&stop.stop_requested())throw Cancelled{};s.append(exr_sample(b,i));}
        if(projection_&&!c.level_x&&!c.level_y){
            try{
                if(c.deep())deep_.accept(b,*projection_);
                else{auto local=b;local.chunk.part=0;projection_->accept(local);}
            }catch(const std::runtime_error& e){disable(e.what());}
        }
    }
    ExrStructuredReview finish(const native_exr::Summary& summary,const ExrPartVisitor& visitor={}){
        finish_part(visitor);
        if(result_.parts.size()!=summary.parts||records_!=summary.records||result_.channels.empty())
            throw std::runtime_error("Incomplete EXR structured review");
        result_.summary=summary;result_.native_layout_sha256=chain_;
        return std::move(result_);
    }
};
inline ExrStructuredReview observe_exr_structure(const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const ExrPartVisitor& visitor={},std::stop_token stop={},
    WorkerLimits limits={256*1024*1024,600000,WorkerIsolation::app_container}){
    const auto layout=open_workspace_layout(workspace);const auto before=fingerprint(source,stop);
    static ResourceBudget budget(2ull*1024*1024*1024);
    auto lease=budget.acquire_now(visitor?budget.capacity():64ull*1024*1024);
    ExrStructuredBuilder builder(static_cast<bool>(visitor));
    const auto summary=native_exr::visit_in_worker(worker,artifact,layout.temporary,source,
        [&](const native_exr::Block& b){builder.accept(b,visitor,stop);},limits,stop);
    auto result=builder.finish(summary,visitor);
    if(!audit_unchanged(source,before,stop))throw std::runtime_error("EXR source changed during structured review");
    result.source_sha256=before.sha256;return result;
}
}
