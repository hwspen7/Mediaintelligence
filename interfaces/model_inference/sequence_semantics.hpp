#pragma once
#include "image_processing/image_review_frames.hpp"
#include "model_inference/onnx_inference.hpp"
#include "similarity_search/workspace_index.hpp"

namespace media::sequence {
struct SemanticObservation {
    SequenceObservation sequence;
    FeatureKey key;
    std::vector<std::vector<float>> features;
    std::size_t cache_hits{};
};
inline SemanticObservation observe_semantics(CpuEmbeddingModel& model,const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,std::stop_token stop={},std::size_t max_frames=4096){
    SemanticObservation result;
    result.key=model.rgb_feature_key();
    result.key.preprocessing+="-managed-rgba16-linear-alpha-v2";
    validate_feature_key(result.key);
    const auto limit=std::min<std::uint64_t>(max_frames,64ull*1024*1024/(result.key.dimensions*sizeof(float)));
    if(!limit)throw std::runtime_error("Sequence semantic feature budget");
    const auto layout=open_workspace_layout(workspace);
    FingerprintCache cache(layout.cache/"sequence-embedding.sqlite",DatabaseOpenPolicy::trusted_shared);
    const auto settings=load_workspace_settings(workspace).value;
    static_cast<void>(cache.set_database_page_limit(settings.database_pages));
    result.sequence=observe_sequence(workspace,source,worker,artifact,stop,
        WorkerLimits{256*1024*1024,600000,WorkerIsolation::app_container},
        [&](const PageView& page){
            if(page.index!=result.features.size()||result.features.size()>=limit)
                throw std::runtime_error("Sequence semantic frame or feature budget");
            auto tensor=sequence_embedding_input(page,stop);
            const auto digest=sha256_bytes(std::as_writable_bytes(std::span(tensor)));
            std::vector<float> embedding;
            if(auto cached=cache.load_feature(digest,result.key)){
                const auto normalized=normalize_feature(*cached);
                for(std::size_t i=0;i<cached->size();++i)
                    if(std::abs(static_cast<double>((*cached)[i])-normalized[i])>1e-6)
                        throw std::runtime_error("Invalid cached sequence embedding");
                embedding=std::move(*cached);++result.cache_hits;
            }else{
                embedding=normalize_feature(model.infer(tensor));
                const std::array records{FeatureRecord{digest,embedding}};
                cache.store_features(result.key,records,256ull*1024*1024,stop);
            }
            if(embedding.size()!=result.key.dimensions)throw std::runtime_error("Semantic model dimension mismatch");
            result.features.push_back(std::move(embedding));
        },true);
    if(result.features.size()!=result.sequence.frames.size()||stop.stop_requested())
        throw std::runtime_error("Incomplete sequence semantic observation");
    return result;
}
struct StillFrameMatch {
    std::size_t best_index{},matched_frames{},total_frames{};
    double semantic_similarity{},visual_similarity{};
};
// A white-background frame resemblance is partial review evidence only.
// Even a single-frame animation retains its separate media semantics.
inline StillFrameMatch compare_still_frames(const EmbeddingObservation& still,const SemanticObservation& seq,
    double semantic_min=.9,double visual_min=.97,std::stop_token stop={}){
    if(seq.features.empty()||seq.features.size()!=seq.sequence.frames.size()||
        still.key.model_sha256!=seq.key.model_sha256||still.key.dimensions!=seq.key.dimensions)
        throw std::invalid_argument("Incompatible still and sequence features");
    StillFrameMatch result;result.total_frames=seq.features.size();
    double best=-1.;
    for(std::size_t i=0;i<seq.features.size();++i){
        if(stop.stop_requested())throw Cancelled{};
        const auto semantic=std::clamp(cosine_similarity(still.values,seq.features[i]),0.,1.);
        const auto visual=compare_grids(still.spatial.regions[0],seq.sequence.frames[i].white_grid);
        if(semantic<semantic_min||visual<visual_min)continue;
        ++result.matched_frames;
        const auto score=std::min(semantic,visual);
        if(score>best){
            best=score;result.best_index=i;result.semantic_similarity=semantic;result.visual_similarity=visual;
        }
    }
    return result;
}
struct SemanticMatch {
    SequenceMatch visual;
    double semantic_similarity{},mean_aligned_cosine{};
};
inline SemanticMatch compare_semantics(const SemanticObservation& a,const SemanticObservation& b,std::stop_token stop={}){
    if(a.key!=b.key||a.features.size()!=a.sequence.frames.size()||b.features.size()!=b.sequence.frames.size())
        throw std::invalid_argument("Incompatible sequence semantic observations");
    validate_feature_key(a.key);
    for(const auto* v:{&a,&b})for(const auto& f:v->features)
        if(f.size()!=v->key.dimensions)throw std::invalid_argument("Sequence semantic feature dimension");
    SemanticMatch result;
    result.visual=compare_sequences(a.sequence,b.sequence,stop);
    if(!result.visual.comparable)return result;
    const auto similarity=[&](std::size_t i,std::size_t j){
        if(stop.stop_requested())throw Cancelled{};
        return std::clamp(cosine_similarity(a.features[i],b.features[j]),-1.,1.);
    };
    const auto ordered=[&]{
        const auto n=std::min(a.features.size(),b.features.size());
        double sum=0;
        for(std::size_t i=0;i<n;++i)sum+=similarity(i,i);
        result.mean_aligned_cosine=sum/static_cast<double>(n);
        result.semantic_similarity=std::clamp(sum/static_cast<double>(std::max(a.features.size(),b.features.size())),0.,1.);
    };
    if(a.sequence.summary.kind==Kind::pages){ordered();return result;}
    const auto seconds=[](const FrameEvidence& f){return static_cast<long double>(f.duration.numerator)/f.duration.denominator;};
    const auto total=[&](const SequenceObservation& s){long double t=0;for(const auto& f:s.frames)t+=seconds(f);return t;};
    const auto ta=total(a.sequence),tb=total(b.sequence);
    if(ta==0&&tb==0){ordered();return result;}
    std::size_t i=0,j=0;long double aligned=0,sum=0;
    auto left=seconds(a.sequence.frames.front()),right=seconds(b.sequence.frames.front());
    while(i<a.features.size()&&j<b.features.size()){
        if(stop.stop_requested())throw Cancelled{};
        if(left<=0){if(++i<a.features.size())left=seconds(a.sequence.frames[i]);continue;}
        if(right<=0){if(++j<b.features.size())right=seconds(b.sequence.frames[j]);continue;}
        const auto overlap=std::min(left,right);
        sum+=overlap*similarity(i,j);aligned+=overlap;left-=overlap;right-=overlap;
    }
    if(aligned>0)result.mean_aligned_cosine=std::clamp(static_cast<double>(sum/aligned),-1.,1.);
    result.semantic_similarity=std::clamp(static_cast<double>(sum/std::max(ta,tb)),0.,1.);
    return result;
}
}
