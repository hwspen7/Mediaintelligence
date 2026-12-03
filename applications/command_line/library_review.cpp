#include "similarity_search/ann_index.hpp"
#include "similarity_search/sharded_ann.hpp"
#include "similarity_search/persistent_ann.hpp"
#include "similarity_search/duplicates.hpp"
#include "image_processing/image_intelligence.hpp"
#include "image_processing/image_registration.hpp"
#include "image_processing/projective_geometry.hpp"
#include "model_inference/onnx_inference.hpp"
#include "model_inference/sequence_semantics.hpp"
#include "storage_engine/image_format_registry.hpp"
#include "image_processing/image_route.hpp"
#include "image_processing/image_review_frames.hpp"
#include "professional_media/exr_structured_review.hpp"
#include "system_security/path_policy.hpp"
#include "system_security/private_workspace.hpp"
#include "similarity_search/review_grouping.hpp"
#include "perceptual_quality/representative_quality.hpp"
#include "video_processing/video_review.hpp"
#include "video_processing/video_sampling_clock.hpp"
#include "video_processing/video_candidates.hpp"
#include "video_processing/video_detail_review.hpp"
#include "video_processing/long_video_review.hpp"
#include "video_processing/variable_speed_review.hpp"
#include "video_processing/video_edit_keys.hpp"
#include "similarity_search/workspace_index.hpp"
#include <charconv>
#include <iomanip>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
namespace fs=std::filesystem;
namespace {
constexpr std::size_t max_media=4096,max_frames=32768,max_pairs=65536;
constexpr std::size_t ann_budget=256u*1024u*1024u;
constexpr double cnn_candidate=.80,cnn_review=.90,visual_review=.97;
using Pair=std::pair<std::size_t,std::size_t>;
unsigned number(const fs::path& p){
    const auto s=p.string();unsigned n{};
    const auto result=std::from_chars(s.data(),s.data()+s.size(),n);
    if(result.ec!=std::errc{}||result.ptr!=s.data()+s.size())throw std::invalid_argument("Invalid integer");
    return n;
}
// Ephemeral ordinal labels, NOT content fingerprints or persisted evidence.
std::string label(std::size_t n){
    std::ostringstream out;out<<std::hex<<std::setw(64)<<std::setfill('0')<<n;return out.str();
}
void write_json_string(std::string_view s){
    std::cout<<'"';
    constexpr char hex[]="0123456789abcdef";
    for(char raw:s){
        const auto c=static_cast<unsigned char>(raw);
        if(c=='"'||c=='\\')std::cout<<'\\'<<static_cast<char>(c);
        else if(c<32)std::cout<<"\\u00"<<hex[c>>4]<<hex[c&15];
        else std::cout<<static_cast<char>(c);
    }
    std::cout<<'"';
}
std::string stable_digest(std::string data){
    return media::sha256_bytes(std::as_writable_bytes(std::span(data.data(),data.size())));
}
std::string path_text(const fs::path& p){
    const auto s=p.generic_u8string();
    return {reinterpret_cast<const char*>(s.data()),s.size()};
}
void path_json(const fs::path& p){
    const auto s=p.generic_u8string();
    write_json_string({reinterpret_cast<const char*>(s.data()),s.size()});
}
bool contains(const fs::path& parent,fs::path child){
    for(;;){
        if(fs::equivalent(parent,child))return true;
        auto next=child.parent_path();
        if(next.empty()||next==child)return false;
        child=std::move(next);
    }
}
struct ExrReview {
    media::ExrStructuredReview native;
    std::map<unsigned,std::vector<float>> embeddings;
};
struct Item {
    media::MediaFile file;
    media::FileIdentity identity;
    std::optional<media::EmbeddingObservation> embedding;
    std::optional<media::VideoObservation> video;
    std::string issue;
    std::optional<media::sequence::SemanticObservation> sequence{};
    std::optional<ExrReview> exr{};
};
struct Evidence {
    Pair pair;
    std::string kind;
    double cnn{},visual{},detail_luma{},detail_gradient{};
    unsigned left_region{},right_region{},rotation{};
    std::optional<media::VideoReview> video;
    double secondary_cnn{};
    media::HashEvidence hash;
    std::optional<media::ImageRegistration> registration;
    std::optional<media::LocalGeometry> local;
    std::optional<media::VideoDetailEvidence> fine_video;
    std::optional<media::ProjectiveEvidence> projective;
    std::optional<media::EditReview> edit_forward{},edit_backward{};
    std::optional<media::sequence::SemanticMatch> sequence{};
    bool exr_native_equal{};
    double exr_visual_coverage{};
    std::optional<media::sequence::StillFrameMatch> still_frame{};
};
std::vector<float> frame_vector(const media::VisualGrid& g,unsigned turn=0){
    std::vector<float> result;result.reserve(1+media::visual_dimensions);
    result.push_back(1.f);
    constexpr auto side=media::visual_grid_side;
    for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){
        unsigned bx=x,by=y;
        switch(turn){
            case 1:bx=y;by=side-1-x;break;
            case 2:bx=side-1-x;by=side-1-y;break;
            case 3:bx=side-1-y;by=x;break;
            default:break;
        }
        for(unsigned c=0;c<3;++c)result.push_back(g.values[(by*side+bx)*3+c]);
    }
    return result;
}
std::vector<float> local_vector(const media::LocalPoint& p){
    std::vector<float> values;values.reserve(p.descriptor.size());
    for(auto v:p.descriptor)values.push_back(static_cast<float>(v));
    return values;
}
void add_pair(std::set<Pair>& pairs,std::size_t a,std::size_t b){
    if(a==b)return;
    if(a>b)std::swap(a,b);
    pairs.emplace(a,b);
    if(pairs.size()>max_pairs)throw std::runtime_error("Candidate pair budget exceeded");
}
void ids(std::span<const std::size_t> members){
    std::cout<<'[';bool first=true;
    for(auto n:members){if(!first)std::cout<<',';
            first=false;std::cout<<n;}
    std::cout<<']';
}
int stream_images(const media::WorkspaceLayout& layout,const fs::path& library,
    media::CpuEmbeddingModel& model,const fs::path& worker,const media::ArtifactExpectation& artifact,
    const media::RuntimeSettings& settings){
    auto key=model.rgb_feature_key();
    key.preprocessing+="-all-frame-retrieval-v4";
    const auto scope=stable_digest(path_text(library)+":"+key.model_sha256+":"+key.preprocessing+":"+artifact.sha256);
    media::PersistentGraphIndex graph(layout.cache/("stream-ann-"+scope+".sqlite"),key,settings.database_pages);
    const auto limits=media::large_image_limits();
    std::size_t indexed{},indexed_frames{};
    const auto stable_id=[&](const fs::path& path,const std::string& sha){return stable_digest(path_text(path)+":"+sha);};
    const auto frame_id=[&](const std::string& id,std::size_t i){return stable_digest("frame:"+id+":"+std::to_string(i));};
    // Use a complete source observation on both passes. A single still node
    // retains its ordinary file ID; every actual sequence frame has its own
    // node. No centroid or first frame can hide the rest of a sequence.
    const auto visit=[&](const auto& consumer){
        const auto scan=media::scan_stream(library,[&](const media::MediaFile& file){
            if(file.kind!=media::MediaKind::image)return true;
            const auto source=media::fingerprint(file.path);
            if(source.identity.size!=file.size)throw std::runtime_error("Image changed after discovery");
            const auto id=stable_id(file.path,source.sha256);
            consumer(file,source,id);
            if(media::FileReader(file.path).identity()!=source.identity)throw std::runtime_error("Image identity changed");
            return true;
        });
        if(!scan.complete())throw std::runtime_error("Incomplete streaming image discovery");
    };
    const auto update=graph.synchronize_stream([&](const media::PersistentGraphIndex::Emitter& emit){
        visit([&](const media::MediaFile& file,const media::Fingerprint& source,const std::string& id){
            if(media::is_exr_source(file.path)){
                std::size_t parts=0;
                const auto native=media::observe_exr_structure(layout.root,file.path,worker,artifact,
                    [&](unsigned part,media::RgbView view){
                        emit(frame_id(id,part),[&]{return media::normalize_feature(model.infer_rgb(view));});++parts;
                    },{},limits);
                if(native.source_sha256!=source.sha256)throw std::runtime_error("EXR stream source mismatch");
                ++indexed;indexed_frames+=parts;return;
            }
            std::size_t frames=0;
            const auto seq=media::visit_review_frames(layout.root,file.path,worker,artifact,
                [&](media::RgbView view,std::size_t index,const std::string& sha){
                    if(sha!=source.sha256||index!=frames)throw std::runtime_error("Image frame identity");
                    const auto node=view.sample_domain=="rgba16_white_review_rgb8"?frame_id(id,index):id;
                    emit(node,[&]{return media::normalize_feature(model.infer_rgb(view));});
                    ++frames;
                },{},limits);
            if(!frames||(!seq&&frames!=1)||(seq&&frames!=seq->frames.size()))
                throw std::runtime_error("Image frame coverage");
            ++indexed;indexed_frames+=frames;
        });
    });
    if(graph.size()!=indexed_frames)throw std::runtime_error("Streaming frame graph membership mismatch");
    const auto version=graph.data_version();
    std::cout<<std::setprecision(17)<<"{\"kind\":\"header\",\"review_only\":true,\"mutation_authorized\":false,\"scope\":\"image_candidates\",\"exhaustive\":false,\"frame_index_schema\":3}\n";
    std::size_t queried{},queried_frames{};
    // Feature equality is a retrieval hint, never decoded raster equality.
    // Bind the digest to the exact model and preprocessing namespace.
    const auto feature_digest=[&](const std::string& id){
        auto values=graph.load(id);
        if(!values)throw std::runtime_error("Missing semantic frame feature");
        return stable_digest(key.model_sha256+":"+key.preprocessing+":"+media::sha256_bytes(std::as_writable_bytes(std::span(*values))));
    };
    const auto hits_for=[&](const std::string& id){
        const auto values=graph.load(id);
        if(!values)throw std::runtime_error("Image frame membership changed during query");
        const auto hits=graph.search(*values,33,64);
        std::cout<<'[';bool first=true;
        for(const auto& hit:hits)if(hit.content_sha256!=id&&hit.similarity>=cnn_candidate){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<"{\"id\":";write_json_string(hit.content_sha256);std::cout<<",\"cosine\":"<<hit.similarity<<'}';
        }
        std::cout<<']';
    };
    visit([&](const media::MediaFile& file,const media::Fingerprint& source,const std::string& id){
        if(media::is_exr_source(file.path)){
            std::vector<std::pair<unsigned,std::string>> nodes;
            const auto native=media::observe_exr_structure(layout.root,file.path,worker,artifact,
                [&](unsigned part,media::RgbView){nodes.emplace_back(part,frame_id(id,part));}, {},limits);
            if(native.source_sha256!=source.sha256)throw std::runtime_error("EXR query source mismatch");
            std::cout<<"{\"kind\":\"image\",\"id\":";write_json_string(id);
            std::cout<<",\"path\":";path_json(file.path);
            std::cout<<",\"source_sha256\":";write_json_string(source.sha256);
            std::cout<<",\"native_exr_layout_sha256\":";write_json_string(native.native_layout_sha256);
            std::cout<<",\"owner_type\":\"exr\",\"sequence_frames\":"<<nodes.size()<<",\"candidates\":[]}\n";
            for(std::size_t i=0;i<nodes.size();++i){
                std::cout<<"{\"kind\":\"image_frame\",\"owner\":";write_json_string(id);
                std::cout<<",\"index\":"<<i<<",\"source_index\":"<<nodes[i].first<<",\"id\":";write_json_string(nodes[i].second);
                std::cout<<",\"feature_sha256\":";write_json_string(feature_digest(nodes[i].second));
                std::cout<<",\"candidates\":";hits_for(nodes[i].second);std::cout<<"}\n";
            }
            ++queried;queried_frames+=nodes.size();return;
        }
        std::vector<std::string> nodes;
        const auto seq=media::visit_review_frames(layout.root,file.path,worker,artifact,
            [&](media::RgbView view,std::size_t index,const std::string& sha){
                if(sha!=source.sha256||index!=nodes.size())throw std::runtime_error("Image query frame identity");
                nodes.push_back(view.sample_domain=="rgba16_white_review_rgb8"?frame_id(id,index):id);
            },{},limits);
        if(nodes.empty()||(!seq&&nodes.size()!=1)||(seq&&nodes.size()!=seq->frames.size()))
            throw std::runtime_error("Incomplete image query frames");
        std::cout<<"{\"kind\":\"image\",\"id\":";write_json_string(id);
        std::cout<<",\"path\":";path_json(file.path);
        std::cout<<",\"source_sha256\":";write_json_string(source.sha256);
        std::cout<<",\"owner_type\":";write_json_string(seq?"sequence":"still");
        if(seq){std::cout<<",\"sequence_review_sha256\":";write_json_string(media::sequence::sequence_review_digest(*seq));}
        if(!seq){std::cout<<",\"feature_sha256\":";write_json_string(feature_digest(id));}
        std::cout<<",\"sequence_frames\":"<<(seq?nodes.size():0)<<",\"candidates\":";
        if(seq)std::cout<<"[]";else hits_for(id);
        std::cout<<"}\n";
        if(seq)for(std::size_t i=0;i<nodes.size();++i){
            std::cout<<"{\"kind\":\"image_frame\",\"owner\":";write_json_string(id);
            std::cout<<",\"index\":"<<i<<",\"id\":";write_json_string(nodes[i]);
            std::cout<<",\"feature_sha256\":";write_json_string(feature_digest(nodes[i]));
            std::cout<<",\"candidates\":";hits_for(nodes[i]);std::cout<<"}\n";
        }
        ++queried;queried_frames+=nodes.size();
    });
    if(queried!=indexed||queried_frames!=indexed_frames||graph.size()!=indexed_frames||graph.data_version()!=version)
        throw std::runtime_error("Incomplete or changed streaming frame graph query");
    std::cout<<"{\"kind\":\"footer\",\"complete\":true,\"images\":"<<queried<<",\"frame_nodes\":"<<queried_frames
        <<",\"inserted\":"<<update.inserted<<",\"retained\":"<<update.retained<<",\"removed\":"<<update.removed<<"}\n";
    return 0;
}
int stream_image_visual(const media::WorkspaceLayout& layout,const fs::path& library,
    const fs::path& worker,const media::ArtifactExpectation& artifact,
    const media::RuntimeSettings& settings,bool hashes){
    const media::FeatureKey key{std::string(64,'0'),hashes?"stream-image-hash-v3-all-frames":"stream-image-grid-v3-all-frames",
        hashes?127u:static_cast<unsigned>(1+media::visual_dimensions)};
    const auto scope=stable_digest(path_text(library)+":"+key.preprocessing+":"+artifact.sha256);
    media::PersistentGraphIndex graph(layout.cache/("stream-visual-"+scope+".sqlite"),key,settings.database_pages);
    const auto limits=media::large_image_limits();
    struct Node {std::string id;std::size_t source_index;std::vector<std::vector<float>> queries;};
    const auto visit=[&](const auto& consumer){
        const auto scan=media::scan_stream(library,[&](const media::MediaFile& file){
            if(file.kind!=media::MediaKind::image)return true;
            const auto source=media::fingerprint(file.path);
            if(source.identity.size!=file.size)throw std::runtime_error("Visual image changed after discovery");
            const auto id=stable_digest(path_text(file.path)+":"+source.sha256);
            std::vector<Node> nodes;
            std::size_t work{};
            const auto append=[&](media::RgbView view,std::size_t index){
                std::vector<std::vector<float>> queries;
                if(hashes){
                    const auto h=media::perceptual_image(media::describe_detail(view));
                    if(h.informative)for(unsigned turn=0;turn<4;++turn)queries.push_back(media::hash_vector(h,turn));
                }else{
                    const auto signature=media::describe_image(view);
                    for(const auto& region:signature.regions)
                        for(unsigned turn=0;turn<4;++turn)queries.push_back(frame_vector(region,turn));
                }
                if(queries.empty())return;
                const auto bytes=queries.size()*key.dimensions*sizeof(float);
                if(nodes.size()>=4096||bytes>128u*1024u*1024u-work)
                    throw std::runtime_error("Visual frame query budget");
                work+=bytes;
                nodes.push_back({stable_digest(key.preprocessing+":"+id+":"+std::to_string(index)),index,std::move(queries)});
            };
            std::string type="still";
            if(media::is_exr_source(file.path)){
                type="exr";
                const auto native=media::observe_exr_structure(layout.root,file.path,worker,artifact,
                    [&](unsigned part,media::RgbView view){append(view,part);},{},limits);
                if(native.source_sha256!=source.sha256)throw std::runtime_error("EXR visual source mismatch");
            }else{
                const auto sequence=media::visit_review_frames(layout.root,file.path,worker,artifact,
                    [&](media::RgbView view,std::size_t index,const std::string& sha){
                        if(sha!=source.sha256)throw std::runtime_error("Visual frame identity changed");
                        append(view,index);
                    },{},limits);
                if(sequence)type="sequence";
            }
            consumer(file,source,id,type,nodes);
            if(media::FileReader(file.path).identity()!=source.identity)throw std::runtime_error("Visual image identity changed");
            return true;
        });
        if(!scan.complete())throw std::runtime_error("Incomplete visual image stream");
    };
    std::size_t indexed{},indexed_nodes{};
    const auto update=graph.synchronize_stream([&](const media::PersistentGraphIndex::Emitter& emit){
        visit([&](const auto&,const auto&,const auto&,const auto&,const auto& nodes){
            for(const auto& node:nodes){emit(node.id,[&]{return node.queries.front();});++indexed_nodes;}
            ++indexed;
        });
    });
    if(graph.size()!=indexed_nodes)throw std::runtime_error("Visual graph size mismatch");
    const auto version=graph.data_version();
    std::cout<<std::setprecision(17)<<"{\"kind\":\"header\",\"review_only\":true,\"mutation_authorized\":false,\"scope\":\"image_candidates\",\"exhaustive\":false,\"frame_index_schema\":3}\n";
    std::size_t queried{},queried_nodes{};
    visit([&](const media::MediaFile& file,const media::Fingerprint& source,const std::string& id,const std::string& type,const auto& nodes){
        // Owner records have no feature vector in these channels. Even a
        // still uses a distinct node so channels never alias one another.
        std::cout<<"{\"kind\":\"image\",\"id\":";write_json_string(id);
        std::cout<<",\"path\":";path_json(file.path);
        std::cout<<",\"source_sha256\":";write_json_string(source.sha256);
        std::cout<<",\"owner_type\":";write_json_string(type);
        std::cout<<",\"sequence_frames\":"<<nodes.size()<<",\"owner_indexed\":false,\"candidates\":[]}\n";
        for(std::size_t i=0;i<nodes.size();++i){
            const auto& node=nodes[i];
            if(!graph.load(node.id))throw std::runtime_error("Visual graph member changed");
            std::map<std::string,double> matches;
            for(const auto& q:node.queries)for(const auto& hit:graph.search(q,33,64)){
                if(hit.content_sha256!=node.id&&hit.similarity>=(hashes?.62:.95))
                    matches[hit.content_sha256]=std::max(matches[hit.content_sha256],hit.similarity);
            }
            std::cout<<"{\"kind\":\"image_frame\",\"owner\":";write_json_string(id);
            std::cout<<",\"index\":"<<i<<",\"source_index\":"<<node.source_index<<",\"id\":";write_json_string(node.id);
            std::cout<<",\"candidates\":[";
            bool first=true;
            for(const auto& [other,score]:matches){
                if(!first)std::cout<<',';
                first=false;
                std::cout<<"{\"id\":";write_json_string(other);std::cout<<",\"cosine\":"<<score<<'}';
            }
            std::cout<<"]}\n";++queried_nodes;
        }
        ++queried;
    });
    if(indexed!=queried||indexed_nodes!=queried_nodes||graph.size()!=indexed_nodes||graph.data_version()!=version)
        throw std::runtime_error("Visual graph membership changed");
    std::cout<<"{\"kind\":\"footer\",\"complete\":true,\"images\":"<<queried<<",\"frame_nodes\":"<<queried_nodes
        <<",\"inserted\":"<<update.inserted<<",\"retained\":"<<update.retained<<",\"removed\":"<<update.removed<<"}\n";
    return 0;
}
int stream_videos(const media::WorkspaceLayout& layout,const fs::path& library,
    media::CpuEmbeddingModel& model,const fs::path& worker,const media::ArtifactExpectation& artifact,
    const media::RuntimeSettings& settings,bool visual=false){
    auto key=model.rgb_feature_key();key.preprocessing="stream-video-rgb32-v1";
    if(visual)key={std::string(64,'0'),"stream-video-grid-v1",1+media::visual_dimensions};
    const auto scope=stable_digest(path_text(library)+":"+key.model_sha256+":"+key.preprocessing);
    media::PersistentGraphIndex graph(layout.cache/("stream-video-"+scope+".sqlite"),key,settings.database_pages);
    const media::WorkerLimits limits{256u*1024u*1024u,120000,media::WorkerIsolation::app_container};
    std::size_t indexed{},anchors{};
    const auto visit=[&](const auto& consumer){
        const auto scan=media::scan_stream(library,[&](const media::MediaFile& file){
            if(file.kind!=media::MediaKind::video)return true;
            const auto source=media::fingerprint(file.path);
            if(source.identity.size!=file.size)throw std::runtime_error("Video changed after discovery");
            const auto id=stable_digest(path_text(file.path)+":"+source.sha256);
            auto observation=media::observe_video_paged(worker,artifact,layout.temporary,file.path,1000,32768,limits);
            if(observation.identity!=source.identity)throw std::runtime_error("Video observation identity changed");
            if(observation.samples.size()<3){
                observation=media::observe_video(worker,artifact,layout.temporary,file.path,250,limits);
                if(observation.identity!=source.identity)throw std::runtime_error("Short video observation identity changed");
            }
            const auto selected=media::select_video_anchors(observation,8);
            consumer(file,source,id,observation,selected);
            if(media::FileReader(file.path).identity()!=source.identity)throw std::runtime_error("Video changed during streaming retrieval");
            return true;
        });
        if(!scan.complete())throw std::runtime_error("Incomplete streaming video discovery");
    };
    const auto anchor_id=[&](const std::string& id,const media::VideoSample& sample){
        if(!sample.has_detail)throw std::runtime_error("Missing actual decoded thumbnail");
        // Include actual pixel identity and nominal time in the node key.
        auto rgb=sample.rgb_detail;
        auto high=sample.precise_rgb16;
        const auto digest=sample.color_profile?media::sha256_bytes(std::as_writable_bytes(std::span(high))):media::sha256_bytes(rgb);
        return stable_digest(id+":"+std::to_string(sample.frame.milliseconds)+":"+digest);
    };
    const auto update=graph.synchronize_stream([&](const media::PersistentGraphIndex::Emitter& emit){
        visit([&](const auto&,const auto&,const std::string& id,const auto& observation,const auto& selected){
            for(auto i:selected){
                const auto& sample=observation.samples[i];
                emit(anchor_id(id,sample),[&]{return visual?frame_vector(sample.frame.grid):
                    media::normalize_feature(model.infer_rgb({32,32,sample.rgb_detail,"video_review",{},media::video_precise_rgb(sample)}));});
                ++anchors;
            }
            ++indexed;
        });
    });
    if(graph.size()!=anchors)throw std::runtime_error("Video graph membership mismatch");
    const auto version=graph.data_version();
    std::cout<<std::setprecision(17)<<"{\"kind\":\"header\",\"review_only\":true,\"mutation_authorized\":false,\"scope\":\"video_candidates\",\"exhaustive\":false}\n";
    std::size_t queried{},queried_anchors{};
    visit([&](const media::MediaFile& file,const media::Fingerprint& source,const std::string& id,
        const auto& observation,const auto& selected){
        std::cout<<"{\"kind\":\"video\",\"id\":";write_json_string(id);
        std::cout<<",\"path\":";path_json(file.path);
        std::cout<<",\"source_sha256\":";write_json_string(source.sha256);
        std::cout<<",\"anchors\":[";
        bool first_anchor=true;
        for(auto i:selected){
            const auto& sample=observation.samples[i];
            const auto aid=anchor_id(id,sample);
            const auto values=graph.load(aid);
            if(!values)throw std::runtime_error("Video anchor membership changed");
            if(!first_anchor)std::cout<<',';
            first_anchor=false;
            std::cout<<"{\"id\":";write_json_string(aid);
            std::cout<<",\"candidates\":[";
            bool first_hit=true;
            std::map<std::string,double> matches;
            const auto collect=[&](const std::vector<float>& q){
                for(const auto& hit:graph.search(q,65,128))if(hit.content_sha256!=aid&&hit.similarity>=(visual?.95:.90))
                    matches[hit.content_sha256]=std::max(matches[hit.content_sha256],hit.similarity);
            };
            collect(*values);
            if(visual)collect(frame_vector(media::center_video_query(sample.frame.grid)));
            for(const auto& [other,score]:matches){
                if(!first_hit)std::cout<<',';
                first_hit=false;
                std::cout<<"{\"id\":";write_json_string(other);std::cout<<",\"cosine\":"<<score<<'}';
            }
            std::cout<<"]}";++queried_anchors;
        }
        std::cout<<"]}\n";++queried;
    });
    if(indexed!=queried||anchors!=queried_anchors||graph.size()!=anchors||graph.data_version()!=version)
        throw std::runtime_error("Incomplete or changed video graph query");
    std::cout<<"{\"kind\":\"footer\",\"complete\":true,\"videos\":"<<queried<<",\"anchors\":"<<anchors
        <<",\"inserted\":"<<update.inserted<<",\"retained\":"<<update.retained<<",\"removed\":"<<update.removed<<"}\n";
    return 0;
}
int stream_edit_keys(const media::WorkspaceLayout& layout,const fs::path& library,
    const fs::path& worker,const media::ArtifactExpectation& artifact){
    const media::WorkerLimits limits{256u*1024u*1024u,120000,media::WorkerIsolation::app_container};
    std::cout<<"{\"kind\":\"header\",\"scope\":\"video_edit_keys\",\"review_only\":true,\"mutation_authorized\":false,\"exhaustive\":false,\"schema\":1}\n";
    std::size_t files{},samples{},keys{};
    const auto scan=media::scan_stream(library,[&](const media::MediaFile& file){
        if(file.kind!=media::MediaKind::video)return true;
        const auto source=media::fingerprint(file.path);
        if(source.identity.size!=file.size)throw std::runtime_error("Edit stream source changed");
        std::cout<<"{\"kind\":\"video_start\",\"path\":";path_json(file.path);
        std::cout<<",\"source_sha256\":";write_json_string(source.sha256);std::cout<<"}\n";
        const auto decode=[&](unsigned period){
            std::size_t i{};
            const auto summary=media::stream_video_pages(worker,artifact,layout.temporary,file.path,period,
                media::video_timeline_limit,64,[&](std::span<const media::VideoSample> page){
                    for(const auto& sample:page){
                        const auto values=media::video_edit_keys(sample);
                        std::cout<<"{\"kind\":\"anchor\",\"period_ms\":"<<period<<",\"sample\":"<<i++<<",\"keys\":[";
                        bool first=true;
                        for(auto key:values){if(!first)std::cout<<',';first=false;std::cout<<key;}
                        std::cout<<"]}\n";++samples;keys+=values.size();
                    }
                },limits,{},false,true);
            if(summary.identity!=source.identity||summary.samples!=i)throw std::runtime_error("Edit key stream identity or count");
            return i;
        };
        const auto primary=decode(1000);
        const auto dense=primary<4?decode(250):0;
        if(media::FileReader(file.path).identity()!=source.identity)throw std::runtime_error("Edit stream source changed");
        std::cout<<"{\"kind\":\"video_end\",\"primary_samples\":"<<primary<<",\"dense_samples\":"<<dense<<"}\n";
        ++files;return true;
    });
    if(!scan.complete()||!std::cout)throw std::runtime_error("Incomplete edit key stream");
    std::cout<<"{\"kind\":\"footer\",\"complete\":true,\"videos\":"<<files<<",\"samples\":"<<samples<<",\"keys\":"<<keys<<"}\n";
    return 0;
}
void print_edit(const media::EditReview& v,unsigned source_period,unsigned target_period){
    std::cout<<"{\"review_only\":true,\"mutation_authorized\":false,\"search_incomplete\":"<<(v.incomplete?"true":"false")
        <<",\"approximate_retrieval\":"<<(v.approximate_retrieval?"true":"false")
        <<",\"geometry_approximate\":"<<(v.geometry_approximate?"true":"false")
        <<",\"geometry_incomplete\":"<<(v.geometry_incomplete?"true":"false")
        <<",\"ambiguous\":"<<(v.ambiguous?"true":"false")
            <<",\"source_ambiguous\":"<<(v.source_ambiguous?"true":"false")
            <<",\"alternative_incomplete\":"<<(v.alternative_incomplete?"true":"false")
            <<",\"alternative_matched\":"<<v.alternative_matched
            <<",\"alternative_coverage_ratio\":"<<v.alternative_coverage_ratio
        <<",\"source_period_ms\":"<<source_period<<",\"target_period_ms\":"<<target_period
        <<",\"source_verified_coverage\":"<<v.source_verified_coverage<<",\"target_verified_coverage\":"<<v.target_verified_coverage
        <<",\"pair_checks\":"<<v.pair_checks<<",\"transition_checks\":"<<v.transition_checks
        <<",\"geometry_checks\":"<<v.geometry_checks
            <<",\"geometry_seed_checks\":"<<v.geometry_seed_checks
            <<",\"geometry_shortlist_pruned\":"<<v.geometry_shortlist_pruned
            <<",\"geometry_skipped_full_coverage\":"<<(v.geometry_skipped_full_coverage?"true":"false")<<",\"source_native_geometry_samples\":"<<v.source_native_geometry_samples
        <<",\"target_native_geometry_samples\":"<<v.target_native_geometry_samples<<",\"segments\":[";
    bool first=true;
    for(const auto& s:v.segments){
        if(!first)std::cout<<',';
        first=false;
        std::cout<<"{\"source_first\":"<<s.source_first<<",\"source_last\":"<<s.source_last
            <<",\"target_first\":"<<s.target_first<<",\"target_last\":"<<s.target_last
            <<",\"matched\":"<<s.matched<<",\"mean_similarity\":"<<s.mean_similarity
            <<",\"speed_ratio\":"<<s.speed_ratio<<",\"spatial_mode\":"<<static_cast<unsigned>(s.spatial)
            <<",\"reverse\":"<<(s.reverse?"true":"false")<<",\"geometric_anchors\":"<<s.geometric_anchors
            <<",\"representative_transform\":";
        if(s.geometric_anchors){
            std::cout<<'[';bool initial=true;
            for(auto x:s.representative_transform){if(!initial)std::cout<<',';initial=false;std::cout<<x;}
            std::cout<<']';
        }else std::cout<<"null";
        std::cout<<'}';
    }
    std::cout<<"]}";
}
void require_identity(const Item& item){
    if(media::FileReader(item.file.path).identity()!=item.identity)
        throw std::runtime_error("Media identity changed during review");
}
}
int wmain(int argc,wchar_t** argv){
    try{
        if((argc==12||argc==13)&&std::wstring_view(argv[1])==L"--sequence-semantic"){
            namespace seq=media::sequence;
            const media::ArtifactExpectation expected{number(argv[9]),fs::path(argv[10]).string()};
            media::CpuEmbeddingModel model(argv[3],{number(argv[4]),fs::path(argv[5]).string()},number(argv[6]),number(argv[7]));
            const auto left=seq::observe_semantics(model,argv[2],argv[11],argv[8],expected);
            std::optional<seq::SemanticObservation> right;
            std::optional<seq::SemanticMatch> comparison;
            if(argc==13){
                right=seq::observe_semantics(model,argv[2],argv[12],argv[8],expected);
                comparison=seq::compare_semantics(left,*right);
            }
            // Collect all evidence before emitting success or any provisional rows.
            std::vector<std::string> digests;
            digests.reserve(left.features.size());
            for(const auto& vector:left.features)
                digests.push_back(stable_digest(media::encode_feature(left.key,vector)));
            std::cout<<std::setprecision(17);
            for(std::size_t i=0;i<left.features.size();++i){
                const auto& frame=left.sequence.frames[i];
                std::cout<<"{\"schema\":1,\"kind\":\"frame\",\"index\":"<<i
                    <<",\"width\":"<<frame.width<<",\"height\":"<<frame.height<<",\"rgba16le_sha256\":\""
                    <<frame.rgba_sha256<<"\",\"embedding_sha256\":\""<<digests[i]<<"\",\"mean_alpha\":"<<frame.mean_alpha
                    <<",\"color_domain\":"<<static_cast<unsigned>(frame.color)<<",\"duration\":";
                if(left.sequence.summary.kind==seq::Kind::pages)std::cout<<"null";
                else std::cout<<"{\"numerator\":"<<frame.duration.numerator<<",\"denominator\":"<<frame.duration.denominator<<"}";
                std::cout<<",\"previous_cosine\":";
                if(i)std::cout<<media::cosine_similarity(left.features[i-1],left.features[i]);else std::cout<<"null";
                std::cout<<"}\n";
            }
            std::cout<<"{\"schema\":1,\"kind\":\"footer\",\"complete\":true,\"review_only\":true,\"mutation_authorized\":false"
                <<",\"frames\":"<<left.features.size()<<",\"source_sha256\":\""<<left.sequence.source_sha256
                <<"\",\"model_sha256\":\""<<left.key.model_sha256<<"\",\"embedding_dimensions\":"<<left.key.dimensions
                <<",\"color_policy\":\"per_frame\",\"preprocessing\":";
            write_json_string(left.key.preprocessing);
            if(comparison){
                std::cout<<",\"comparison\":{\"source_sha256\":\""<<right->sequence.source_sha256
                    <<"\",\"frames\":"<<right->features.size()<<",\"comparable\":"<<(comparison->visual.comparable?"true":"false")
                    <<",\"visual_similarity\":"<<comparison->visual.visual_similarity<<",\"coverage\":"<<comparison->visual.coverage
                    <<",\"semantic_similarity\":"<<comparison->semantic_similarity<<",\"mean_aligned_cosine\":"<<comparison->mean_aligned_cosine
                    <<",\"exact_decoded_frames\":"<<(comparison->visual.exact_decoded_frames?"true":"false")
                    <<",\"full_review_match\":"<<(comparison->visual.full_review_match()?"true":"false")<<"}";
            }
            std::cout<<"}\n";return 0;
        }
        const bool streaming=argc==15&&std::wstring_view(argv[14])==L"--stream-images";
        const bool streaming_video=argc==15&&(std::wstring_view(argv[14])==L"--stream-videos"||std::wstring_view(argv[14])==L"--stream-video-grid");
        const bool streaming_edit=argc==15&&std::wstring_view(argv[14])==L"--stream-video-edit-keys";
        const bool streaming_visual=argc==15&&(std::wstring_view(argv[14])==L"--stream-image-grid"||std::wstring_view(argv[14])==L"--stream-image-hash");
        const bool force_subset=(argc==16&&std::wstring_view(argv[14])==L"--verify-subset")||
            (argc==20&&std::wstring_view(argv[18])==L"--verify-subset");
        const bool subset=force_subset||(argc==16&&std::wstring_view(argv[14])==L"--subset")||
            (argc==20&&std::wstring_view(argv[18])==L"--subset");
        if(argc!=14&&argc!=18&&!streaming&&!streaming_video&&!streaming_visual&&!streaming_edit&&!subset)throw std::invalid_argument("Usage: media_library_review <workspace> <library> <model> <model-bytes> <model-sha256> <dimensions> <threads> <image-worker> <image-bytes> <image-sha256> <video-worker> <video-bytes> <video-sha256> [second-model second-bytes second-sha256 second-dimensions] [--subset manifest | --verify-subset manifest | --stream-images | --stream-videos]");
        const auto layout=media::open_workspace_layout(argv[1]);
        const auto library=media::checked_absolute_path(argv[2]);
        media::require_real_directory_chain(library);
        if(contains(layout.root,library)||contains(library,layout.root))
            throw std::invalid_argument("Workspace and library overlap");
        const fs::path iw=argv[8],vw=argv[11];
        const media::ArtifactExpectation ie{number(argv[9]),fs::path(argv[10]).string()};
        const media::ArtifactExpectation ve{number(argv[12]),fs::path(argv[13]).string()};
        static_cast<void>(media::verify_artifact(iw,ie));static_cast<void>(media::verify_artifact(vw,ve));
        if(streaming_edit)return stream_edit_keys(layout,library,vw,ve);
        media::CpuEmbeddingModel model(argv[3],{number(argv[4]),fs::path(argv[5]).string()},number(argv[6]),number(argv[7]));
        const auto model_key=model.rgb_feature_key();
        std::unique_ptr<media::CpuEmbeddingModel> secondary;
        if(argc==18||argc==20)secondary=std::make_unique<media::CpuEmbeddingModel>(argv[14],
            media::ArtifactExpectation{number(argv[15]),fs::path(argv[16]).string()},number(argv[17]),number(argv[7]));
        const auto settings=media::load_workspace_settings(layout.root).value;
        if(streaming)return stream_images(layout,library,model,iw,ie,settings);
        if(streaming_video)return stream_videos(layout,library,model,vw,ve,settings,std::wstring_view(argv[14])==L"--stream-video-grid");
        if(streaming_visual)return stream_image_visual(layout,library,iw,ie,settings,std::wstring_view(argv[14])==L"--stream-image-hash");
        media::Inventory inventory;
        if(subset){
            const fs::path manifest=argv[argc-1];
            if(media::FileReader(manifest).identity().size>1024*1024)
                throw std::runtime_error("Subset manifest byte budget");
            std::ifstream input(manifest,std::ios::binary);
            if(!input)throw std::runtime_error("Cannot open subset manifest");
            std::set<fs::path> seen;
            std::string line;
            while(std::getline(input,line)){
                if(line.empty()||line.size()>32768||line.find('\0')!=std::string::npos||line.find('\r')!=std::string::npos)
                    throw std::runtime_error("Invalid subset line");
                const auto relative=fs::path(std::u8string(reinterpret_cast<const char8_t*>(line.data()),line.size()));
                if(relative.is_absolute()||relative.has_root_path())throw std::runtime_error("Subset requires relative paths");
                for(const auto& part:relative)if(part==".."||part==".")throw std::runtime_error("Invalid subset path component");
                const auto path=media::checked_absolute_path(library/relative);
                media::require_real_directory_chain(path.parent_path());
                if(!contains(library,path.parent_path())||!seen.insert(path).second)
                    throw std::runtime_error("Outside or duplicate subset member");
                const auto kind=media::classify(path);
                if(kind==media::MediaKind::other||inventory.files.size()>=32)
                    throw std::runtime_error("Unsupported subset member or capacity");
                inventory.files.push_back({path,kind,media::FileReader(path).identity().size});
            }
            if(!input.eof()||inventory.files.empty())throw std::runtime_error("Incomplete subset");
        }else{
        const auto scanned=media::scan_stream(library,[&](const media::MediaFile& f){
            if(f.kind!=media::MediaKind::other){
                if(inventory.files.size()>=max_media)throw std::runtime_error("Media library review exceeds bounded preview capacity");
                inventory.files.push_back(f);
            }
            return true;
        });
        if(!scanned.complete())throw std::runtime_error("Incomplete media discovery");
        }
        std::ranges::sort(inventory.files,{},&media::MediaFile::path);
        std::vector<Item> items;items.reserve(inventory.files.size());
        std::map<fs::path,std::size_t> path_ids;
        for(const auto& f:inventory.files){
            const auto identity=media::FileReader(f.path).identity();
            if(identity.size!=f.size)throw std::runtime_error("Media size changed after scan");
            path_ids.emplace(f.path,items.size());items.push_back({f,identity,{},{},{}});
        }
        const auto exact=media::find_exact_duplicates(inventory,settings.workers);
        if(!exact.complete())throw std::runtime_error("Exact verification incomplete");
        std::vector<std::vector<std::size_t>> exact_groups;
        std::vector<std::size_t> exact_id(items.size(),items.size());
        for(const auto& g:exact.groups){
            std::vector<std::size_t> members;
            for(const auto& f:g.files){
                const auto id=path_ids.at(f.path);
                if(f.fingerprint.identity!=items[id].identity)throw std::runtime_error("Exact identity mismatch");
                exact_id[id]=exact_groups.size();members.push_back(id);
            }
            exact_groups.push_back(std::move(members));
        }
        auto image_limits=media::large_image_limits();
        media::WorkerLimits video_limits{256u*1024u*1024u,120000,media::WorkerIsolation::app_container};
        std::size_t images{},frames{},videos{},issues{},cache_hits{},secondary_hits{};
        std::size_t sequences{},sequence_frames{},exr_files{},exr_parts{},exr_visual_parts{};
        const auto sequence_limit=std::min<std::size_t>(8192,64u*1024u*1024u/(model_key.dimensions*sizeof(float)));
        const auto can_sequence=[](const fs::path& path){
            const auto* f=media::image_format_for_path(path);
            return f&&media::image_route(f->extension,media::professional_raw_available).sequence_capable;
        };
        for(auto& item:items){
            require_identity(item);
            try{
                if(item.file.kind==media::MediaKind::image&&media::is_exr_source(item.file.path)){
                    ExrReview observation;
                    observation.native=media::observe_exr_structure(layout.root,item.file.path,iw,ie,
                        [&](unsigned part,media::RgbView view){
                            if(exr_visual_parts+observation.embeddings.size()>=std::min<std::size_t>(8192,64u*1024u*1024u/(model_key.dimensions*sizeof(float))))
                                throw std::runtime_error("EXR visual feature budget");
                            observation.embeddings.emplace(part,media::normalize_feature(model.infer_rgb(view)));
                        },{},image_limits);
                    exr_visual_parts+=observation.embeddings.size();exr_parts+=observation.native.parts.size();++exr_files;
                    observation.native.channels.clear(); // Per-file quality retains full statistics; candidate review retains part identity and digest.
                    item.exr=std::move(observation);
                }else if(item.file.kind==media::MediaKind::image){
                    try{
                        item.embedding=media::observe_embedding(model,layout.root,item.file.path,iw,ie,{},image_limits,secondary.get());
                        if(item.embedding->key!=model_key)
                            throw std::runtime_error("Image/embedding evidence mismatch");
                        ++images;if(item.embedding->cache_hit)++cache_hits;
                        if(item.embedding->secondary_cache_hit)++secondary_hits;
                    }catch(const std::bad_alloc&){throw;}
                    catch(const media::Cancelled&){throw;}
                    catch(const std::exception& still_error){
                        item.embedding.reset();
                        if(!can_sequence(item.file.path)||sequence_frames>=sequence_limit)throw;
                        try{
                            auto full=media::sequence::observe_semantics(model,layout.root,item.file.path,iw,ie,{},
                                sequence_limit-sequence_frames);
                            if(full.features.empty()||full.features.size()>sequence_limit-sequence_frames||
                                media::FileReader(item.file.path).identity()!=item.identity)
                                throw std::runtime_error("Sequence source or feature budget mismatch");
                            sequence_frames+=full.features.size();++sequences;
                            item.sequence=std::move(full);
                        }catch(const std::bad_alloc&){throw;}
                        catch(const media::Cancelled&){throw;}
                        catch(const std::exception& sequence_error){
                            throw std::runtime_error(std::string("Still: ")+still_error.what()+"; sequence: "+sequence_error.what());
                        }
                    }
                }else{
                    item.video=media::observe_video_paged(vw,ve,layout.temporary,item.file.path,1000,
                        static_cast<unsigned>(max_frames-frames),video_limits);
                    if(item.video->identity!=item.identity)throw std::runtime_error("Video identity mismatch");
                    if(item.video->samples.size()>max_frames-frames)throw std::runtime_error("Video frame budget exceeded");
                    frames+=item.video->samples.size();++videos;
                }
            }catch(const std::bad_alloc&){throw;}
            catch(const std::exception& e){item.embedding.reset();item.video.reset();item.sequence.reset();item.exr.reset();item.issue=e.what();++issues;}
            require_identity(item);
        }
        std::set<Pair> pairs;
        std::vector<Evidence> evidence;
        std::vector<media::ReviewEdge> edges;
        const auto eligible=[&](std::size_t a,std::size_t b){
            return a!=b&&!items[a].identity.same_object(items[b].identity)&&
                !(exact_id[a]!=items.size()&&exact_id[a]==exact_id[b]);
        };
        std::size_t cnn_pairs{},visual_added_pairs{},secondary_added_pairs{},hash_added_pairs{},registration_attempts{},registration_deferred{};
        std::size_t local_added_pairs{},local_index_points{},local_attempts{},local_deferred{},projective_attempts{},projective_deferred{},cnn_shards{},cnn_peak_shard{},persistent_added_pairs{},persistent_nodes{};
        media::PersistentGraphUpdate persistent_update;
        if(images){
            {
                std::vector<media::FeatureRecord> records;
                std::map<std::string,std::size_t> lookup;
                std::vector<std::size_t> owners;
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding){
                    auto key=label(i);records.push_back({key,items[i].embedding->values});
                    lookup.emplace(std::move(key),i);owners.push_back(i);
                }
                const auto search=media::search_sharded(model_key,records);
                cnn_shards=search.shards;cnn_peak_shard=search.peak_shard_records;
                for(std::size_t k=0;k<owners.size();++k)for(const auto& hit:search.matches[k]){
                    const auto j=lookup.at(hit.content_sha256),i=owners[k];
                    if(hit.similarity>=cnn_candidate&&eligible(i,j))add_pair(pairs,i,j);
                }
            }
            cnn_pairs=pairs.size();
            if(!issues&&!subset){
                // Stable content/path IDs, not invocation-local ordinals.
                // No graph mutation on an incomplete decode scan.
                const auto scope=stable_digest(path_text(library)+":"+model_key.model_sha256+":"+model_key.preprocessing);
                media::PersistentGraphIndex graph(layout.cache/("ann-"+scope+".sqlite"),model_key);
                std::vector<media::FeatureRecord> records;
                std::vector<std::size_t> owners;
                std::map<std::string,std::size_t> lookup;
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding){
                    const auto id=stable_digest(path_text(items[i].file.path)+":"+items[i].embedding->source_sha256);
                    records.push_back({id,items[i].embedding->values});owners.push_back(i);lookup.emplace(id,i);
                }
                persistent_update=graph.synchronize(records);
                persistent_nodes=static_cast<std::size_t>(graph.size());
                for(std::size_t k=0;k<records.size();++k)
                    for(const auto& hit:graph.search(records[k].values,33,64)){
                        const auto j=lookup.at(hit.content_sha256),i=owners[k];
                        if(hit.similarity>=cnn_candidate&&eligible(i,j))add_pair(pairs,i,j);
                    }
                persistent_added_pairs=pairs.size()-cnn_pairs;
            }
            if(secondary){
                media::ApproximateFeatureIndex index(secondary->rgb_feature_key(),images,ann_budget);
                std::map<std::string,std::size_t> lookup;
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding){
                    auto key=label(i);index.add({key,items[i].embedding->secondary_values});lookup.emplace(std::move(key),i);
                }
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding)
                    for(const auto& hit:index.search(items[i].embedding->secondary_values,32,64,128)){
                        const auto j=lookup.at(hit.content_sha256);
                        if(hit.similarity>=cnn_candidate&&eligible(i,j))add_pair(pairs,i,j);
                    }
            }
            secondary_added_pairs=pairs.size()-cnn_pairs-persistent_added_pairs;
            {
                // Independent candidate channel: full grids are indexed once;
                // rotated full/region queries are checked with spatial geometry.
                // Reverse queries recover containment in either direction.
                media::FeatureKey key{std::string(64,'0'),"image-grid-candidate-v1",1+media::visual_dimensions};
                media::ApproximateFeatureIndex index(key,images,ann_budget);
                std::map<std::string,std::size_t> lookup;
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding){
                    auto id=label(i);
                    index.add({id,frame_vector(items[i].embedding->spatial.regions[0])});
                    lookup.emplace(std::move(id),i);
                }
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding)
                    for(const auto& region:items[i].embedding->spatial.regions)
                        for(unsigned turn=0;turn<4;++turn)
                            for(const auto& hit:index.search(frame_vector(region,turn),32,64,128)){
                                const auto j=lookup.at(hit.content_sha256);
                                if(eligible(i,j)&&media::compare_grids(items[j].embedding->spatial.regions[0],region,turn)>=visual_review)
                                    add_pair(pairs,i,j);
                            }
            }
            visual_added_pairs=pairs.size()-cnn_pairs-secondary_added_pairs-persistent_added_pairs;
            {
                std::size_t informative{};
                for(const auto& item:items)if(item.embedding&&item.embedding->perceptual.informative)++informative;
                if(informative){
                    media::FeatureKey key{std::string(64,'0'),"phash-dhash-v1",127};
                    media::ApproximateFeatureIndex index(key,informative,ann_budget);
                    std::map<std::string,std::size_t> lookup;
                    for(std::size_t i=0;i<items.size();++i)if(items[i].embedding&&items[i].embedding->perceptual.informative){
                        auto id=label(i);index.add({id,media::hash_vector(items[i].embedding->perceptual,0)});lookup.emplace(std::move(id),i);
                    }
                    for(std::size_t i=0;i<items.size();++i)if(items[i].embedding&&items[i].embedding->perceptual.informative)
                        for(unsigned turn=0;turn<4;++turn)
                            for(const auto& hit:index.search(media::hash_vector(items[i].embedding->perceptual,turn),32,64,128)){
                                const auto j=lookup.at(hit.content_sha256);
                                if(!eligible(i,j))continue;
                                const auto h=media::compare_perceptual(items[j].embedding->perceptual,items[i].embedding->perceptual);
                                if(h.p_distance<=10&&h.d_distance<=14)add_pair(pairs,i,j);
                            }
                }
            }
            hash_added_pairs=pairs.size()-cnn_pairs-secondary_added_pairs-visual_added_pairs-persistent_added_pairs;
            const auto before_local=pairs.size();
            std::map<Pair,unsigned> local_votes;
            {
                std::vector<Pair> points;
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding){
                    const auto& features=items[i].embedding->local.points;
                    const auto n=std::min<std::size_t>(12,features.size());
                    for(std::size_t j=0;j<n;++j)points.emplace_back(i,j*features.size()/n);
                }
                local_index_points=points.size();
                if(!points.empty()){
                    media::FeatureKey key{std::string(64,'0'),"local-patch-v1",64};
                    media::ApproximateFeatureIndex index(key,points.size(),ann_budget);
                    std::map<std::string,Pair> lookup;
                    for(std::size_t k=0;k<points.size();++k){
                        const auto [i,j]=points[k];
                        auto id=label(k);
                        index.add({id,local_vector(items[i].embedding->local.points[j])});
                        lookup.emplace(std::move(id),points[k]);
                    }
                    for(std::size_t i=0;i<items.size();++i)if(items[i].embedding){
                        const auto& features=items[i].embedding->local.points;
                        const auto n=std::min<std::size_t>(24,features.size());
                        std::map<std::size_t,unsigned> votes;
                        for(std::size_t j=0;j<n;++j){
                            const auto& p=features[j*features.size()/n];
                            std::set<std::size_t> seen;
                            for(const auto& hit:index.search(local_vector(p),32,64,128)){
                                const auto [other,k]=lookup.at(hit.content_sha256);
                                if(hit.similarity>=.93&&eligible(i,other)&&
                                    media::local_detail::distance(p,items[other].embedding->local.points[k])<=1200)
                                    seen.insert(other);
                            }
                            for(auto other:seen)++votes[other];
                        }
                        for(const auto& [other,count]:votes)if(count>=3){
                            const Pair pair_key{std::min(i,other),std::max(i,other)};
                            local_votes[pair_key]=std::max(local_votes[pair_key],count);
                            add_pair(pairs,i,other);
                        }
                    }
                }
            }
            local_added_pairs=pairs.size()-before_local;
            if(force_subset)for(std::size_t i=0;i<items.size();++i)if(items[i].embedding)
                for(std::size_t j=i+1;j<items.size();++j)if(items[j].embedding&&eligible(i,j))add_pair(pairs,i,j);
            // Run independent local verification before the lower-priority
            // fallback candidates. The global work cap is reported, not hidden.
            std::vector<Pair> ordered(pairs.begin(),pairs.end());
            std::sort(ordered.begin(),ordered.end(),[&](const Pair& a,const Pair& b){
                const auto votes=[&](const Pair& p){
                    const auto it=local_votes.find(p);return it==local_votes.end()?0u:it->second;
                };
                const auto av=votes(a),bv=votes(b);
                return av!=bv?av>bv:a<b;
            });
            for(const auto& p:ordered){
                const auto& a=items[p.first];const auto& b=items[p.second];
                const auto cnn=media::cosine_similarity(a.embedding->values,b.embedding->values);
                const auto full=media::compare_images(a.embedding->spatial,b.embedding->spatial,false);
                const auto any=media::compare_images(a.embedding->spatial,b.embedding->spatial,true);
                const auto detail=media::compare_detail(a.embedding->detail,b.embedding->detail,full.quarter_turns);
                const auto cnn2=secondary?media::cosine_similarity(a.embedding->secondary_values,b.embedding->secondary_values):cnn;
                const auto h=media::compare_perceptual(a.embedding->perceptual,b.embedding->perceptual);
                std::string kind=std::max(cnn,cnn2)>=cnn_candidate?"semantic_candidate":"visual_candidate";
                std::optional<media::ImageRegistration> registration;
                if(cnn>=cnn_review&&full.similarity>=visual_review&&detail.informative&&
                   detail.luma_similarity>=.94&&detail.gradient_cosine>=.90){
                    kind="image_full_candidate";edges.push_back({p.first,p.second,full.similarity});
                }else if(any.similarity>=visual_review&&(any.left_region||any.right_region))kind="image_region_candidate";
                if(kind!="image_full_candidate"&&(kind=="image_region_candidate"||std::max(cnn,cnn2)>=.85||(h.informative&&h.p_distance<=10&&h.d_distance<=14))){
                    if(registration_attempts<256){
                        ++registration_attempts;
                        const auto& ag=a.embedding->spatial.regions[0];const auto& bg=b.embedding->spatial.regions[0];
                        registration=media::register_image(a.embedding->detail,b.embedding->detail,ag.width,ag.height,bg.width,bg.height);
                        if(registration->verified)kind=registration->area==1?"image_photometric_candidate":"image_registered_region_candidate";
                    }else ++registration_deferred;
                }
                std::optional<media::LocalGeometry> local;
                if(a.embedding->local.points.size()>=8&&b.embedding->local.points.size()>=8){
                    if(local_attempts<512){
                        ++local_attempts;
                        local=media::verify_local(a.embedding->local,b.embedding->local);
                        if(local->verified&&(kind=="semantic_candidate"||kind=="visual_candidate"||kind=="image_region_candidate"))
                            kind="image_local_geometry_candidate";
                    }else ++local_deferred;
                }
                std::optional<media::ProjectiveEvidence> projective;
                if(local&&!local->verified&&local->matches>=12&&kind!="image_full_candidate"){
                    if(projective_attempts<128){
                        ++projective_attempts;
                        projective=media::verify_projective(a.embedding->local,b.embedding->local);
                        if(projective->verified&&(kind=="semantic_candidate"||kind=="visual_candidate"||kind=="image_region_candidate"))
                            kind="image_projective_candidate";
                    }else ++projective_deferred;
                }
                const auto match=kind=="image_full_candidate"?full:any;
                evidence.push_back({p,std::move(kind),cnn,match.similarity,detail.luma_similarity,detail.gradient_cosine,match.left_region,match.right_region,match.quarter_turns,{},cnn2,h,std::move(registration),std::move(local),{},std::move(projective)});
            }
        }
        const auto image_pairs=pairs.size();pairs.clear();
        // Structured EXR equality never authorizes source mutation: header
        // metadata and alternative chunk layouts are outside this digest.
        std::map<std::string,std::vector<std::size_t>> native_exr_groups;
        std::set<Pair> exr_candidates;
        std::vector<media::FeatureRecord> exr_records;
        std::vector<std::size_t> exr_owners;
        std::map<std::string,std::size_t> exr_lookup;
        auto exr_key=model_key;exr_key.preprocessing+="-exr-part-review-v1";
        for(std::size_t i=0;i<items.size();++i)if(items[i].exr){
            const auto& x=*items[i].exr;
            auto& same=native_exr_groups[x.native.native_layout_sha256];
            for(auto j:same)if(eligible(i,j))add_pair(exr_candidates,i,j);
            same.push_back(i);
            for(const auto& [part,feature]:x.embeddings){
                const auto id=stable_digest(path_text(items[i].file.path)+":"+x.native.source_sha256+":"+std::to_string(part));
                exr_lookup.emplace(id,i);exr_owners.push_back(i);exr_records.push_back({id,feature});
            }
        }
        if(!exr_records.empty()){
            const auto search=media::search_sharded(exr_key,exr_records);
            for(std::size_t k=0;k<exr_records.size();++k)for(const auto& hit:search.matches[k]){
                const auto i=exr_owners[k],j=exr_lookup.at(hit.content_sha256);
                if(hit.similarity>=cnn_candidate&&eligible(i,j))add_pair(exr_candidates,i,j);
            }
        }
        if(force_subset)for(std::size_t i=0;i<items.size();++i)if(items[i].exr)
            for(std::size_t j=i+1;j<items.size();++j)if(items[j].exr&&eligible(i,j))add_pair(exr_candidates,i,j);
        for(const auto& pair:exr_candidates){
            const auto& a=*items[pair.first].exr;const auto& b=*items[pair.second].exr;
            const bool equal=a.native.native_layout_sha256==b.native.native_layout_sha256;
            double sum=0;std::size_t matched=0;
            for(const auto& [part,feature]:a.embeddings){
                const auto it=b.embeddings.find(part);
                if(it!=b.embeddings.end()&&a.native.parts[part].storage==b.native.parts[part].storage){
                    sum+=std::clamp(media::cosine_similarity(feature,it->second),0.,1.);++matched;
                }
            }
            const auto total=std::max(a.native.parts.size(),b.native.parts.size());
            const auto coverage=static_cast<double>(matched)/static_cast<double>(total);
            const auto score=sum/static_cast<double>(total);
            if(!equal&&score<cnn_candidate)continue;
            Evidence row{};row.pair=pair;row.kind="exr_structured_candidate";
            row.exr_native_equal=equal;row.exr_visual_coverage=coverage;row.cnn=score;row.visual=equal?1.:score;
            evidence.push_back(std::move(row));
        }
        std::size_t sequence_pairs{},sequence_nodes{},sequence_cache_hits{};
        std::vector<media::ReviewEdge> sequence_edges;
        media::PersistentGraphUpdate sequence_update;
        if(sequences||(!subset&&!issues)){
            std::vector<media::FeatureRecord> records;
            std::vector<std::size_t> owners;
            std::map<std::string,std::size_t> lookup;
            std::optional<media::FeatureKey> key=model.rgb_feature_key();
            key->preprocessing+="-managed-rgba16-linear-alpha-v2";
            for(std::size_t i=0;i<items.size();++i)if(items[i].sequence){
                const auto& obs=*items[i].sequence;
                sequence_cache_hits+=obs.cache_hits;
                if(*key!=obs.key)throw std::runtime_error("Sequence feature namespace mismatch");
                for(std::size_t frame=0;frame<obs.features.size();++frame){
                    const auto id=stable_digest(path_text(items[i].file.path)+":"+obs.sequence.source_sha256+
                        ":frame:"+std::to_string(frame));
                    if(!lookup.emplace(id,i).second)throw std::runtime_error("Duplicate sequence frame identity");
                    records.push_back({id,obs.features[frame]});owners.push_back(i);
                }
            }
            if(!key||records.size()!=sequence_frames)throw std::runtime_error("Sequence index coverage mismatch");
            std::set<Pair> candidates;
            const auto collect=[&](std::size_t k,const auto& hits){
                const auto i=owners[k];
                for(const auto& hit:hits){
                    const auto j=lookup.at(hit.content_sha256);
                    if(hit.similarity>=cnn_candidate&&eligible(i,j)&&
                        items[i].sequence->sequence.summary.kind==items[j].sequence->sequence.summary.kind)
                        add_pair(candidates,i,j);
                }
            };
            if(!subset&&!issues){
                const auto scope=stable_digest(path_text(library)+":"+key->model_sha256+":"+key->preprocessing+":"+ie.sha256);
                media::PersistentGraphIndex graph(layout.cache/("sequence-ann-"+scope+".sqlite"),*key,settings.database_pages);
                sequence_update=graph.synchronize(records);
                sequence_nodes=static_cast<std::size_t>(graph.size());
                if(sequence_nodes!=records.size())throw std::runtime_error("Incomplete persistent sequence membership");
                for(std::size_t k=0;k<records.size();++k)
                    collect(k,graph.search(records[k].values,33,64));
            }else if(!records.empty()){
                const auto result=media::search_sharded(*key,records);
                for(std::size_t k=0;k<records.size();++k)collect(k,result.matches[k]);
            }
            // Deterministic decoded timeline equality must not depend on ANN
            // recall, even when thousands of same-owner frames crowd top-k.
            std::map<std::string,std::vector<std::size_t>> exact_timelines;
            for(std::size_t i=0;i<items.size();++i)if(items[i].sequence){
                auto& prior=exact_timelines[media::sequence::sequence_review_digest(items[i].sequence->sequence)];
                for(auto j:prior)if(eligible(j,i))add_pair(candidates,j,i);
                prior.push_back(i);
            }
            if(force_subset)for(std::size_t i=0;i<items.size();++i)if(items[i].sequence)
                for(std::size_t j=i+1;j<items.size();++j)if(items[j].sequence&&eligible(i,j))add_pair(candidates,i,j);
            sequence_pairs=candidates.size();
            std::uint64_t remaining=1000000000;
            for(const auto& pair:candidates){
                const auto& left=*items[pair.first].sequence;const auto& right=*items[pair.second].sequence;
                const auto work=static_cast<std::uint64_t>(left.features.size()+right.features.size())*
                    (key->dimensions+media::sequence::grid_dimensions);
                if(work>remaining)throw std::runtime_error("Sequence timeline comparison work budget");
                remaining-=work;
                const auto match=media::sequence::compare_semantics(left,right);
                if(!match.visual.comparable||
                    (!match.visual.exact_decoded_frames&&match.semantic_similarity<cnn_candidate&&
                        match.visual.visual_similarity<visual_review))continue;
                Evidence row{};
                row.pair=pair;row.kind="sequence_candidate";
                row.cnn=match.semantic_similarity;row.visual=match.visual.visual_similarity;row.sequence=match;
                if(match.visual.full_review_match())sequence_edges.push_back({pair.first,pair.second,1.});
                evidence.push_back(std::move(row));
            }
        }
        std::size_t still_sequence_pairs{};
        if(sequences&&images){
            std::set<Pair> candidates;
            // Small libraries and verification tiles use full cross-product;
            // larger libraries retrieve against a still-only index so the
            // sequence's own frames cannot crowd out still-image neighbors.
            if(force_subset||static_cast<std::uint64_t>(images)*sequence_frames<=65536){
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding)
                    for(std::size_t j=0;j<items.size();++j)if(items[j].sequence&&eligible(i,j))add_pair(candidates,i,j);
            }else{
                media::ApproximateFeatureIndex index(model_key,images,ann_budget);
                std::map<std::string,std::size_t> still_ids;
                for(std::size_t i=0;i<items.size();++i)if(items[i].embedding){
                    const auto id=label(i);still_ids.emplace(id,i);index.add({id,items[i].embedding->values});
                }
                for(std::size_t j=0;j<items.size();++j)if(items[j].sequence)
                    for(const auto& f:items[j].sequence->features)
                        for(const auto& hit:index.search(f,32,64,128))
                            if(hit.similarity>=cnn_candidate&&eligible(still_ids.at(hit.content_sha256),j))
                                add_pair(candidates,still_ids.at(hit.content_sha256),j);
            }
            std::uint64_t remaining=1000000000;
            for(const auto& pair:candidates){
                const auto i=items[pair.first].embedding?pair.first:pair.second;
                const auto j=i==pair.first?pair.second:pair.first;
                const auto& seq=*items[j].sequence;
                const auto work=static_cast<std::uint64_t>(seq.features.size())*(model_key.dimensions+media::visual_dimensions);
                if(work>remaining)throw std::runtime_error("Still sequence verification work budget");
                remaining-=work;
                const auto match=media::sequence::compare_still_frames(*items[i].embedding,seq,cnn_review,visual_review);
                if(!match.matched_frames)continue;
                Evidence row{};row.pair=pair;row.kind="still_sequence_frame_candidate";
                row.cnn=match.semantic_similarity;row.visual=match.visual_similarity;row.still_frame=match;
                evidence.push_back(std::move(row));++still_sequence_pairs;
            }
        }
        std::size_t video_anchor_count{},video_anchor_added_pairs{},video_cnn_count{},video_cnn_added_pairs{},video_cnn_cache_hits{},video_cnn_deferred{},variable_deferred{},variable_cells{},variable_alignment_work{},fixed_deferred{},fixed_work{},dense_frames{},adaptive_cross_rate_count{},adaptive_cadence_unavailable{};
        std::size_t edit_pair_work{},edit_transition_work{},edit_geometry_work{},edit_deferred{},edit_added_pairs{},edit_suppressed_keys{};
        if(frames){
            media::FeatureKey frame_key{std::string(64,'0'),"video-grid-candidate-v1",1+media::visual_dimensions};
            {
            media::ApproximateFeatureIndex index(frame_key,frames,ann_budget);
            std::map<std::string,std::size_t> lookup;
            std::size_t id{};
            for(std::size_t i=0;i<items.size();++i)if(items[i].video)
                for(const auto& sample:items[i].video->samples){
                    auto key=label(id++);index.add({key,frame_vector(sample.frame.grid)});lookup.emplace(std::move(key),i);
                }
            for(std::size_t i=0;i<items.size();++i)if(items[i].video)
                for(const auto& sample:items[i].video->samples)
                    for(const auto& hit:index.search(frame_vector(sample.frame.grid),32,64,128)){
                        const auto j=lookup.at(hit.content_sha256);
                        if(hit.similarity>=.95&&eligible(i,j))add_pair(pairs,i,j);
                    }
            }
            const auto before_anchors=pairs.size();
            {
                std::vector<Pair> anchors;
                for(std::size_t i=0;i<items.size();++i)if(items[i].video)
                    for(auto j:media::select_video_anchors(*items[i].video))anchors.emplace_back(i,j);
                video_anchor_count=anchors.size();
                media::ApproximateFeatureIndex index(frame_key,anchors.size(),ann_budget);
                std::map<std::string,Pair> lookup;
                for(std::size_t k=0;k<anchors.size();++k){
                    const auto [i,j]=anchors[k];
                    auto key=label(k);
                    index.add({key,frame_vector(items[i].video->samples[j].frame.grid)});
                    lookup.emplace(std::move(key),anchors[k]);
                }
                for(const auto& [i,j]:anchors){
                    const auto& grid=items[i].video->samples[j].frame.grid;
                    for(bool crop:{false,true}){
                        const auto query=crop?media::center_video_query(grid):grid;
                        for(const auto& hit:index.search(frame_vector(query),128,256,512)){
                            const auto [other,k]=lookup.at(hit.content_sha256);
                            if(!eligible(i,other))continue;
                            const auto& target=items[other].video->samples[k].frame.grid;
                            const auto mode=crop?media::VideoSpatialMode::left_center_crop:media::VideoSpatialMode::full;
                            if(media::review_detail::spatial_score(grid,target,mode)>=.97)add_pair(pairs,i,other);
                        }
                    }
                }
            }
            video_anchor_added_pairs=pairs.size()-before_anchors;
            const auto before_cnn=pairs.size();
            {
                // Distinct preprocessing namespace: a 32x32 decoded RGB
                // area thumbnail is not a full-resolution image embedding.
                auto key=model_key;
                key.preprocessing="video-rgb32-area-clip-v1";
                media::FingerprintCache cache(layout.cache/"video-embedding.sqlite",media::DatabaseOpenPolicy::trusted_shared);
                static_cast<void>(cache.set_database_page_limit(settings.database_pages));
                struct Anchor {std::size_t file;std::vector<float> embedding;};
                std::vector<Anchor> anchors;
                constexpr std::size_t anchor_budget=4096;
                for(std::size_t i=0;i<items.size();++i)if(items[i].video){
                    auto& observation=*items[i].video;
                    for(auto j:media::select_video_anchors(observation,8)){
                        if(anchors.size()==anchor_budget){++video_cnn_deferred;continue;}
                        auto& sample=observation.samples[j];
                        if(!sample.has_detail)throw std::runtime_error("Missing video RGB thumbnail");
                        const auto digest=sample.color_profile?media::sha256_bytes(std::as_writable_bytes(std::span(sample.precise_rgb16))):media::sha256_bytes(sample.rgb_detail);
                        auto cached=cache.load_feature(digest,key);
                        std::vector<float> values;
                        if(cached){
                            const auto normalized=media::normalize_feature(*cached);
                            for(std::size_t k=0;k<normalized.size();++k)
                                if(std::abs(static_cast<double>(normalized[k])-(*cached)[k])>1e-6)
                                    throw std::runtime_error("Invalid cached video embedding");
                            values=std::move(*cached);++video_cnn_cache_hits;
                        }else{
                            values=media::normalize_feature(model.infer_rgb({32,32,sample.rgb_detail,"video_review",{},media::video_precise_rgb(sample)}));
                            const std::array records{media::FeatureRecord{digest,values}};
                            cache.store_features(key,records,64ull*1024*1024);
                        }
                        anchors.push_back({i,std::move(values)});
                    }
                }
                video_cnn_count=anchors.size();
                if(!anchors.empty()){
                    media::ApproximateFeatureIndex index(key,anchors.size(),ann_budget);
                    std::map<std::string,std::size_t> lookup;
                    for(std::size_t k=0;k<anchors.size();++k){
                        auto id=label(k);index.add({id,anchors[k].embedding});lookup.emplace(std::move(id),k);
                    }
                    std::map<Pair,unsigned> votes;
                    for(const auto& anchor:anchors){
                        std::set<std::size_t> seen;
                        for(const auto& hit:index.search(anchor.embedding,64,128,256)){
                            const auto other=anchors[lookup.at(hit.content_sha256)].file;
                            if(hit.similarity>=.90&&eligible(anchor.file,other))seen.insert(other);
                        }
                        for(auto other:seen){
                            const Pair directed{anchor.file,other};
                            auto& count=votes[directed];
                            if(++count==2)add_pair(pairs,anchor.file,other);
                            if(votes.size()>max_pairs*2)throw std::runtime_error("Video CNN vote budget exceeded");
                        }
                    }
                }
            }
            video_cnn_added_pairs=pairs.size()-before_cnn;
            if(!force_subset){
                const auto before_edit=pairs.size();
                // Preview retrieval: bounded file-level inverted keys. The
                // disk-backed stream indexes all decoded timeline samples.
                std::map<std::uint32_t,std::set<std::size_t>> posting;
                std::size_t work{};
                for(std::size_t i=0;i<items.size();++i)if(items[i].video)
                    for(auto j:media::select_video_anchors(*items[i].video,64))
                        for(auto key:media::video_edit_keys(items[i].video->samples[j])){
                            if(++work>4000000)throw std::runtime_error("Edit retrieval posting budget");
                            auto& ids=posting[key];if(ids.size()<65)ids.insert(i);
                        }
                std::map<Pair,unsigned> votes;
                for(const auto& [key,ids]:posting){
                    static_cast<void>(key);
                    if(ids.size()>64){++edit_suppressed_keys;continue;}
                    for(auto i=ids.begin();i!=ids.end();++i)for(auto j=std::next(i);j!=ids.end();++j){
                        if(!eligible(*i,*j))continue;
                        if(++votes[{*i,*j}]==2)add_pair(pairs,*i,*j);
                        if(votes.size()>max_pairs*4)throw std::runtime_error("Edit candidate vote budget");
                    }
                }
                edit_added_pairs=pairs.size()-before_edit;
            }
            if(force_subset)for(std::size_t i=0;i<items.size();++i)if(items[i].video)
                for(std::size_t j=i+1;j<items.size();++j)if(items[j].video&&eligible(i,j))add_pair(pairs,i,j);
            std::size_t cells{},long_work{};
            for(const auto& p:pairs){
                auto& a=items[p.first];auto& b=items[p.second];
                std::optional<media::VideoObservation> short_a,short_b;
                auto* left=&*a.video;auto* right=&*b.video;
                if(left->samples.size()<3||right->samples.size()<3){
                    // The old single-response path could not compare a
                    // sub-three-second excerpt with a long original.
                    const auto dense_budget=std::min<std::size_t>(32768,65536-dense_frames);
                    if(dense_budget<4||4*(left->samples.size()+right->samples.size())>dense_budget)
                        throw std::runtime_error("Dense short-clip review exceeds tile timeline budget");
                    short_a=media::observe_video_paged(vw,ve,layout.temporary,a.file.path,250,
                        static_cast<unsigned>(dense_budget),video_limits);
                    if(short_a->samples.size()>=dense_budget)throw std::runtime_error("Dense timeline budget exhausted");
                    short_b=media::observe_video_paged(vw,ve,layout.temporary,b.file.path,250,
                        static_cast<unsigned>(dense_budget-short_a->samples.size()),video_limits);
                    dense_frames+=short_a->samples.size()+short_b->samples.size();
                    if(short_a->identity!=a.identity||short_b->identity!=b.identity)
                        throw std::runtime_error("Short review identity mismatch");
                    left=&*short_a;right=&*short_b;
                }
                const auto n=left->samples.size()*right->samples.size();
                std::optional<media::LongVideoReview> long_result;
                media::VideoReview review;
                if(n>262144){
                    const auto work=media::long_anchor_limit*(left->samples.size()+right->samples.size())+media::long_hypothesis_limit*std::min(left->samples.size(),right->samples.size());
                    if(work>8000000u-long_work)throw std::runtime_error("Long video alignment work budget exceeded");
                    long_work+=work;
                    long_result=media::review_long_video(*left,*right);
                    review=std::move(long_result->review);
                }else{
                    if(n>4000000u-cells)throw std::runtime_error("Video alignment budget exceeded");
                    cells+=n;
                    const auto budget=std::min<std::size_t>(16777216,64000000-fixed_work);
                    review=media::review_video(*left,*right,.97,{},budget);
                    fixed_work+=review.search_work;
                    if(review.search_incomplete)++fixed_deferred;
                }
                bool variable_only=false;
                std::size_t previous_matches{};
                for(const auto& segment:review.segments)previous_matches+=segment.matched;
                if((review.segments.size()>=4||review.search_incomplete||static_cast<double>(previous_matches)<.90*static_cast<double>(std::min(left->samples.size(),right->samples.size())))&&std::min(left->samples.size(),right->samples.size())>=4){
                    const auto budget=std::min<std::size_t>(1048576,4000000-variable_cells);
                    const auto alignment=std::min<std::size_t>(16777216,64000000-variable_alignment_work);
                    if(!budget||!alignment)throw std::runtime_error("Variable alignment tile budget exhausted");
                    auto variable=media::review_variable_speed(*left,*right,budget,{},alignment);
                    variable_alignment_work+=variable.alignment_work;
                    std::size_t variable_matches{};
                    for(const auto& segment:variable.review.segments)variable_matches+=segment.matched;
                    variable_cells+=variable.checked_cells;
                    if(!variable.attempted||variable.band_limited)++variable_deferred;
                    if(!variable.review.segments.empty()&&variable_matches>previous_matches){
                        review=std::move(variable.review);variable_only=true;
                    }
                }
                const bool left_short=left->samples.size()<=right->samples.size();
                const auto short_count=std::min(left->samples.size(),right->samples.size()),long_count=std::max(left->samples.size(),right->samples.size());
                const auto prior_coverage=left_short?review.left_coverage:review.right_coverage;
                if(left->period_ms==1000&&right->period_ms==1000&&short_count<=12&&long_count>=4*short_count&&prior_coverage<.90){
                    const auto cap=std::min<std::size_t>(64,65536-dense_frames);
                    if(cap<4*short_count||cap<4)throw std::runtime_error("Adaptive short timeline budget exhausted");
                    // A one-second timeline is already complete. A denser
                    // optional hypothesis may be impossible on low-FPS/VFR
                    // media. Never manufacture repeated frames or relax the clock.
                    const auto& adaptive_item=left_short?a:b;
                    std::optional<media::VideoObservation> dense;
                    try{
                        dense=media::observe_video_paged(vw,ve,layout.temporary,adaptive_item.file.path,250,
                            static_cast<unsigned>(cap),video_limits);
                    }catch(const media::VideoSamplingCadenceUnavailable&){
                        // Only the specific authenticated sampling error is
                        // eligible. Timeout, budget, decoder and identity errors
                        // still propagate and prevent complete publication.
                        require_identity(adaptive_item);
                        ++adaptive_cadence_unavailable;
                    }
                    if(dense){
                        if(dense->identity!=adaptive_item.identity)throw std::runtime_error("Adaptive source identity mismatch");
                        dense_frames+=dense->samples.size();
                        const auto budget=std::min<std::size_t>(1048576,4000000-variable_cells);
                        const auto alignment=std::min<std::size_t>(16777216,64000000-variable_alignment_work);
                        if(!budget||!alignment)throw std::runtime_error("Adaptive alignment tile budget exhausted");
                        if(dense->samples.size()>=4&&long_count>=4){
                            auto refined=media::review_variable_speed(left_short?*dense:*left,left_short?*right:*dense,budget,{},alignment);
                            variable_cells+=refined.checked_cells;variable_alignment_work+=refined.alignment_work;
                            if(refined.band_limited)++variable_deferred;
                            const auto new_coverage=left_short?refined.review.left_coverage:refined.review.right_coverage;
                            if((!refined.review.segments.empty()&&new_coverage>prior_coverage+.02)||short_count<4){
                                if(left_short){short_a=std::move(*dense);left=&*short_a;}
                                else{short_b=std::move(*dense);right=&*short_b;}
                                review=std::move(refined.review);variable_only=true;++adaptive_cross_rate_count;
                            }
                        }
                    }
                }
                double best{};
                for(const auto& segment:review.segments)best=std::max(best,segment.mean_similarity);
                const auto informative=[](const media::VideoObservation& observation){
                    const auto& first=observation.samples.front().frame.grid;
                    bool texture=false,motion=false;
                    for(const auto& sample:observation.samples){
                        texture=texture||media::review_detail::textured(sample.frame.grid);
                        motion=motion||media::compare_grids(first,sample.frame.grid)<.995;
                    }
                    return texture&&motion;
                };
                const bool proposed_full=!variable_only&&media::full_video_support(review,left->samples.size(),right->samples.size())&&
                    informative(*left)&&informative(*right);
                std::optional<media::VideoDetailEvidence> fine;
                // Test the independent full-frame hypothesis even when an
                // interior/crop hypothesis narrowly won the coarse score.
                // This provides negative evidence without promoting a crop.
                if(variable_only){} // Already verified per-frame; never promote variable alignment to a whole-copy edge.
                else if(long_result)fine=long_result->fine;
                else if(review.segments.size()==1){
                    auto hypothesis=review;
                    hypothesis.segments.front().mode=media::VideoSpatialMode::full;
                    if(media::full_video_support(hypothesis,left->samples.size(),right->samples.size())&&
                       informative(*left)&&informative(*right))
                        fine=media::verify_video_detail(*left,*right,hypothesis.segments.front());
                }
                const bool full=proposed_full&&fine&&fine->verified;
                std::optional<media::EditReview> forward,backward;
                if(!full&&std::min(left->samples.size(),right->samples.size())>=4){
                    const auto ensure_geometry=[&](media::VideoObservation& observation,const fs::path& path){
                        if(std::all_of(observation.samples.begin(),observation.samples.end(),[](const auto& sample){return sample.geometry.has_value();}))return;
                        std::size_t pos{};
                        const auto summary=media::stream_video_pages(vw,ve,layout.temporary,path,observation.period_ms,
                            static_cast<unsigned>(observation.samples.size()),64,[&](std::span<const media::VideoSample> page){
                                for(const auto& sample:page){
                                    auto& old=observation.samples.at(pos++);
                                    if(sample.frame.milliseconds!=old.frame.milliseconds||sample.actual_milliseconds!=old.actual_milliseconds||
                                       sample.rgb_detail!=old.rgb_detail||sample.precise_rgb16!=old.precise_rgb16||sample.color_profile!=old.color_profile||!sample.geometry)
                                        throw std::runtime_error("Geometry re-decode evidence mismatch");
                                    old.geometry=sample.geometry;
                                }
                            },video_limits,{},false,true);
                        if(summary.identity!=observation.identity||pos!=observation.samples.size())
                            throw std::runtime_error("Geometry re-decode incomplete");
                    };
                    ensure_geometry(*left,a.file.path);ensure_geometry(*right,b.file.path);
                    const auto run_edit=[&](const auto& x,const auto& y){
                        const auto pair_budget=std::min<std::size_t>(1048576,8000000-edit_pair_work);
                        const auto transition_budget=std::min<std::size_t>(33554432,64000000-edit_transition_work);
                        const auto geometry_budget=std::min<std::size_t>(1024,4096-edit_geometry_work);
                        if(pair_budget<7||!transition_budget)throw std::runtime_error("Complex edit tile budget exhausted");
                        auto v=media::review_edits(x,y,pair_budget,transition_budget,{},geometry_budget);
                        edit_pair_work+=v.pair_checks;edit_transition_work+=v.transition_checks;edit_geometry_work+=v.geometry_checks;
                        if(v.incomplete)++edit_deferred;
                        for(const auto& s:v.segments)best=std::max(best,s.mean_similarity);
                        return v;
                    };
                    forward=run_edit(*left,*right);backward=run_edit(*right,*left);
                }
                const bool complex=(forward&&!forward->segments.empty())||(backward&&!backward->segments.empty());
                if(review.segments.empty()&&!complex)continue;
                if(full)edges.push_back({p.first,p.second,best});
                // Complex edits are review evidence only. They never enter
                // the full-copy clique or archive authorization path.
                if(!review.period_ms)review.period_ms=left->period_ms;
                if(!review.right_period_ms&&left->period_ms!=right->period_ms)review.right_period_ms=right->period_ms;
                evidence.push_back({p,full?"video_full_candidate":complex?"video_complex_edit_candidate":
                    proposed_full?"video_detail_unconfirmed":"video_segment_candidate",
                    0,best,0,0,0,0,0,std::move(review),0,{},{},{},std::move(fine),{},std::move(forward),std::move(backward)});
            }
        }
        if(evidence.size()>max_pairs)throw std::runtime_error("Combined evidence budget exceeded");
        const auto groups=media::review_cliques(items.size(),edges);
        const auto sequence_groups=media::review_cliques(items.size(),sequence_edges);
        std::vector<media::ReviewQuality> qualities;
        for(const auto& item:items){
            media::ReviewQuality q{0,item.identity.size,0,false};
            if(item.embedding){
                const auto& grid=item.embedding->spatial.regions[0];
                q=media::image_quality(item.embedding->detail,grid.width,grid.height,item.identity.size);
            }else if(item.video&&!item.video->samples.empty()){
                // Video resolution is observable; bitrate, audio and HDR quality
                // are not inferred from container size.
                const auto& grid=item.video->samples.front().frame.grid;
                q={static_cast<std::uint64_t>(grid.width)*grid.height,0,0,true};
            }
            qualities.push_back(q);
        }
        for(const auto& item:items)require_identity(item);
        // Verify membership again; an inventory is not an OS snapshot.
        std::size_t observed{};
        if(!subset){
        const auto final_scan=media::scan_stream(library,[&](const media::MediaFile& f){
            if(f.kind!=media::MediaKind::other){
                if(!path_ids.contains(f.path))throw std::runtime_error("Media namespace changed");
                require_identity(items[path_ids.at(f.path)]);++observed;
            }
            return true;
        });
        if(!final_scan.complete()||observed!=items.size())throw std::runtime_error("Media namespace changed");
        }
        std::cout<<std::setprecision(17)<<"{\"review_only\":true,\"mutation_authorized\":false,\"exhaustive_near_search\":false,\"complete\":"
            <<(issues?"false":"true")<<",\"model_sha256\":";
        write_json_string(model_key.model_sha256);
        std::cout<<",\"subset_only\":"<<(subset?"true":"false")<<",\"verification_only\":"<<(force_subset?"true":"false");
        std::cout<<",\"secondary_model_sha256\":";
        if(secondary)write_json_string(secondary->rgb_feature_key().model_sha256);else std::cout<<"null";
        std::cout<<",\"images\":"<<(images+sequences+exr_files)<<",\"exr_files\":"<<exr_files<<",\"exr_parts\":"<<exr_parts
            <<",\"exr_visual_parts\":"<<exr_visual_parts<<",\"still_images\":"<<images<<",\"sequences\":"<<sequences
            <<",\"sequence_frames\":"<<sequence_frames<<",\"sequence_pairs\":"<<sequence_pairs<<",\"still_sequence_pairs\":"<<still_sequence_pairs
            <<",\"sequence_graph_nodes\":"<<sequence_nodes<<",\"sequence_cache_hits\":"<<sequence_cache_hits<<",\"sequence_inserted\":"<<sequence_update.inserted
            <<",\"sequence_retained\":"<<sequence_update.retained<<",\"sequence_removed\":"<<sequence_update.removed
            <<",\"videos\":"<<videos<<",\"embedding_cache_hits\":"<<cache_hits
            <<",\"secondary_cache_hits\":"<<secondary_hits<<",\"secondary_added_pairs\":"<<secondary_added_pairs
            <<",\"local_added_pairs\":"<<local_added_pairs<<",\"local_index_points\":"<<local_index_points
            <<",\"local_attempts\":"<<local_attempts<<",\"local_deferred\":"<<local_deferred
            <<",\"projective_attempts\":"<<projective_attempts<<",\"projective_deferred\":"<<projective_deferred
            <<",\"hash_added_pairs\":"<<hash_added_pairs<<",\"registration_attempts\":"<<registration_attempts
            <<",\"registration_deferred\":"<<registration_deferred
            <<",\"image_pairs\":"<<image_pairs<<",\"cnn_pairs\":"<<cnn_pairs
            <<",\"cnn_shards\":"<<cnn_shards<<",\"cnn_peak_shard\":"<<cnn_peak_shard
            <<",\"persistent_graph_nodes\":"<<persistent_nodes<<",\"persistent_added_pairs\":"<<persistent_added_pairs
            <<",\"persistent_inserted\":"<<persistent_update.inserted<<",\"persistent_retained\":"<<persistent_update.retained
            <<",\"persistent_removed\":"<<persistent_update.removed
            <<",\"visual_added_pairs\":"<<visual_added_pairs<<",\"video_pairs\":"<<pairs.size()
            <<",\"video_anchor_count\":"<<video_anchor_count<<",\"video_anchor_added_pairs\":"<<video_anchor_added_pairs
            <<",\"video_cnn_count\":"<<video_cnn_count<<",\"video_cnn_added_pairs\":"<<video_cnn_added_pairs
            <<",\"video_cnn_cache_hits\":"<<video_cnn_cache_hits<<",\"video_cnn_deferred\":"<<video_cnn_deferred
            <<",\"variable_deferred\":"<<variable_deferred<<",\"variable_cells\":"<<variable_cells
            <<",\"variable_alignment_work\":"<<variable_alignment_work
            <<",\"fixed_deferred\":"<<fixed_deferred<<",\"fixed_work\":"<<fixed_work<<",\"dense_frames\":"<<dense_frames<<",\"adaptive_cross_rate_count\":"<<adaptive_cross_rate_count
            <<",\"adaptive_cadence_unavailable\":"<<adaptive_cadence_unavailable
            <<",\"edit_pair_work\":"<<edit_pair_work<<",\"edit_transition_work\":"<<edit_transition_work
            <<",\"edit_geometry_work\":"<<edit_geometry_work<<",\"edit_deferred\":"<<edit_deferred
            <<",\"edit_added_pairs\":"<<edit_added_pairs<<",\"edit_suppressed_keys\":"<<edit_suppressed_keys
            <<",\"issues\":"<<issues<<",\"files\":[";
        bool first=true;
        for(const auto& item:items){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<"{\"path\":";path_json(item.file.path);std::cout<<",\"issue\":";
            if(item.issue.empty())std::cout<<"null";else write_json_string(item.issue);
            std::cout<<",\"analysis_color_domain\":";
            if(item.embedding)write_json_string(item.embedding->sample_domain);
            else if(item.sequence)write_json_string("per_frame_rgba16_color_review");
            else if(item.exr)write_json_string("exr_per_part_chromaticities_review");
            else if(item.video)write_json_string("video_profile_dependent_review");
            else std::cout<<"null";
            if(item.sequence){std::cout<<",\"sequence_review_sha256\":";write_json_string(media::sequence::sequence_review_digest(item.sequence->sequence));
                std::cout<<",\"sequence_frames\":"<<item.sequence->features.size();}
            std::cout<<",\"alpha_evidence\":";
            if(item.embedding&&item.embedding->alpha.pixels){
                const auto& a=item.embedding->alpha;
                std::cout<<"{\"pixels\":"<<a.pixels<<",\"transparent\":"<<a.transparent<<",\"partial\":"<<a.partial
                    <<",\"opaque\":"<<a.opaque<<",\"mean\":"<<a.sum/static_cast<double>(a.pixels)<<'}';
            }else std::cout<<"null";
            std::cout<<'}';
        }
        const auto group_list=[&](const auto& list){
            bool initial=true;
            for(const auto& group:list){if(!initial)std::cout<<',';
                    initial=false;ids(group);}
        };
        std::cout<<"],\"exact_groups\":[";group_list(exact_groups);
        std::cout<<"],\"review_groups\":[";group_list(groups);
        std::cout<<"],\"sequence_review_groups\":[";group_list(sequence_groups);
        std::cout<<"],\"exact_representatives\":[";
        for(std::size_t i=0;i<exact_groups.size();++i){
            if(i)std::cout<<',';
            std::cout<<media::choose_representative(exact_groups[i],qualities);
        }
        std::cout<<"],\"review_representatives\":[";
        for(std::size_t i=0;i<groups.size();++i){
            if(i)std::cout<<',';
            std::cout<<media::choose_representative(groups[i],qualities);
        }
        std::cout<<"],\"pairs\":[";first=true;
        for(const auto& e:evidence){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<"{\"left\":"<<e.pair.first<<",\"right\":"<<e.pair.second<<",\"kind\":";write_json_string(e.kind);
            std::cout<<",\"cnn\":"<<e.cnn<<",\"visual\":"<<e.visual<<",\"detail_luma\":"<<e.detail_luma<<",\"detail_gradient\":"<<e.detail_gradient<<",\"left_region\":"<<e.left_region
                <<",\"right_region\":"<<e.right_region<<",\"quarter_turns\":"<<e.rotation;
            if(e.still_frame){
                const auto& match=*e.still_frame;
                std::cout<<",\"still_sequence\":{\"sequence_side\":\""<<(items[e.pair.first].sequence?"left":"right")
                    <<"\",\"best_frame_index\":"<<match.best_index<<",\"matched_frames\":"<<match.matched_frames
                    <<",\"total_frames\":"<<match.total_frames<<",\"full_file_match\":false,\"review_only\":true}";
            }
            if(e.sequence){
                const auto& match=*e.sequence;
                std::cout<<",\"sequence\":{\"coverage\":"<<match.visual.coverage
                    <<",\"duration_similarity\":"<<match.visual.duration_similarity
                    <<",\"same_repeat_model\":"<<(match.visual.same_repeat_model?"true":"false")
                    <<",\"exact_decoded_frames\":"<<(match.visual.exact_decoded_frames?"true":"false")
                    <<",\"mean_aligned_cosine\":"<<match.mean_aligned_cosine
                    <<",\"full_review_match\":"<<(match.visual.full_review_match()?"true":"false")
                    <<",\"sample_domain\":\"managed_rgba16_review\",\"review_only\":true}";
            }
            if(e.kind=="exr_structured_candidate"){
                std::cout<<",\"exr\":{\"same_native_block_layout\":"<<(e.exr_native_equal?"true":"false")
                    <<",\"visual_part_coverage\":"<<e.exr_visual_coverage<<",\"review_only\":true,\"metadata_equivalence\":false}";
            }
            if(!e.video&&!e.sequence&&!e.still_frame&&e.kind!="exr_structured_candidate"){
                std::cout<<",\"secondary_cnn\":"<<e.secondary_cnn<<",\"phash_distance\":"<<e.hash.p_distance
                    <<",\"dhash_distance\":"<<e.hash.d_distance<<",\"hash_turn\":"<<e.hash.turn
                    <<",\"hash_informative\":"<<(e.hash.informative?"true":"false");
                if(e.local){
                    const auto& g=*e.local;
                    std::cout<<",\"local_geometry\":{\"verified\":"<<(g.verified?"true":"false")
                        <<",\"matches\":"<<g.matches<<",\"inliers\":"<<g.inliers<<",\"inlier_ratio\":"<<g.inlier_ratio
                        <<",\"scale\":"<<g.scale<<",\"rotation_degrees\":"<<g.rotation_degrees<<",\"rms\":"<<g.rms
                        <<",\"left_extent\":"<<g.left_extent<<",\"right_extent\":"<<g.right_extent
                        <<",\"affine\":"<<(g.affine?"true":"false")<<",\"transform\":[";
                    for(std::size_t k=0;k<g.transform.size();++k){if(k)std::cout<<',';std::cout<<g.transform[k];}
                    std::cout<<"]}";
                }
                if(e.projective){
                    const auto& g=*e.projective;
                    std::cout<<",\"projective\":{\"verified\":"<<(g.verified?"true":"false")
                        <<",\"matches\":"<<g.matches<<",\"inliers\":"<<g.inliers<<",\"inlier_ratio\":"<<g.ratio
                        <<",\"rms\":"<<g.rms<<",\"left_extent\":"<<g.left_extent<<",\"right_extent\":"<<g.right_extent<<",\"homography\":[";
                    for(std::size_t k=0;k<g.homography.size();++k){if(k)std::cout<<',';std::cout<<g.homography[k];}
                    std::cout<<"]}";
                }
                if(e.registration){
                    const auto& r=*e.registration;
                    std::cout<<",\"registration\":{\"verified\":"<<(r.verified?"true":"false")
                        <<",\"correlation\":"<<r.correlation<<",\"gradient\":"<<r.gradient_cosine
                        <<",\"residual\":"<<r.residual<<",\"tile_coverage\":"<<r.tile_coverage<<",\"area\":"<<r.area
                        <<",\"x\":"<<r.x<<",\"y\":"<<r.y<<",\"width\":"<<r.width<<",\"height\":"<<r.height
                        <<",\"turn\":"<<r.turn<<",\"left_is_container\":"<<(r.left_is_container?"true":"false")<<"}";
                }
            }
            if(e.video){
                if(e.fine_video){
                    const auto& d=*e.fine_video;
                    std::cout<<",\"fine_video\":{\"verified\":"<<(d.verified?"true":"false")
                        <<",\"matched\":"<<d.matched<<",\"textured_matches\":"<<d.textured_matches
                        <<",\"checked_cells\":"<<d.checked_cells<<",\"coverage\":"<<d.coverage
                        <<",\"mean_luma\":"<<d.mean_luma<<",\"mean_gradient\":"<<d.mean_gradient<<"}";
                }
                const auto& v=*e.video;
                std::cout<<",\"left_coverage\":"<<v.left_coverage<<",\"right_coverage\":"<<v.right_coverage
                    <<",\"period_ms\":"<<v.period_ms;
                if(v.right_period_ms)std::cout<<",\"left_period_ms\":"<<v.period_ms<<",\"right_period_ms\":"<<v.right_period()
                    <<",\"left_verified_coverage\":"<<v.left_verified_coverage<<",\"right_verified_coverage\":"<<v.right_verified_coverage;
                std::cout<<",\"search_incomplete\":"<<(v.search_incomplete?"true":"false")<<",\"search_work\":"<<v.search_work
                    <<",\"segments\":[";
                bool initial=true;
                for(const auto& s:v.segments){
                    if(!initial)std::cout<<',';
                    initial=false;
                    std::cout<<"{\"left_first\":"<<s.left_first<<",\"left_last\":"<<s.left_last
                        <<",\"right_first\":"<<s.right_first<<",\"right_last\":"<<s.right_last
                        <<",\"matched\":"<<s.matched<<",\"score\":"<<s.mean_similarity
                        <<",\"speed_ratio\":"<<s.speed_ratio<<",\"spatial_mode\":"<<static_cast<unsigned>(s.mode)<<'}';
                }
                std::cout<<']';
                if(e.edit_forward){std::cout<<",\"complex_edit_forward\":";print_edit(*e.edit_forward,v.period_ms,v.right_period());}
                if(e.edit_backward){std::cout<<",\"complex_edit_backward\":";print_edit(*e.edit_backward,v.right_period(),v.period_ms);}
            }
            std::cout<<'}';
        }
        std::cout<<"]}\n";return issues?2:0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
