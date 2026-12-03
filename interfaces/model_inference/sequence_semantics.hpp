#pragma once
#include "image_processing/image_sequence_analysis.hpp"
#include "model_inference/onnx_inference.hpp"

namespace media::sequence {
struct SemanticObservation {
    SequenceObservation sequence;
    FeatureKey key;
    std::vector<std::vector<float>> features;
};
inline SemanticObservation observe_semantics(CpuEmbeddingModel& model,const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,std::stop_token stop={},std::size_t max_frames=4096){
    SemanticObservation result;
    result.key=model.rgb_feature_key();
    result.key.preprocessing+="-rgba16-white-sample-space-v1";
    validate_feature_key(result.key);
    const auto limit=std::min<std::uint64_t>(max_frames,64ull*1024*1024/(result.key.dimensions*sizeof(float)));
    if(!limit)throw std::runtime_error("Sequence semantic feature budget");
    result.sequence=observe_sequence(workspace,source,worker,artifact,stop,
        WorkerLimits{256*1024*1024,600000,WorkerIsolation::app_container},
        [&](const PageView& page){
            if(page.index!=result.features.size()||result.features.size()>=limit)
                throw std::runtime_error("Sequence semantic frame or feature budget");
            const auto n=pixels(page.width,page.height,Limits{});
            if(n>bmp_ipc_limit/8||page.rgba16le.size()!=n*8)
                throw std::runtime_error("Invalid semantic frame extent");
            std::vector<std::byte> rgb(n*3);
            // Quantize the explicitly labeled sample-space white projection
            // only for the existing trusted RGB8 model input contract.
            for(std::size_t i=0;i<n;++i){
                if((i%page.width)==0&&stop.stop_requested())throw Cancelled{};
                const auto p=pixel_at(page.rgba16le,i);
                const std::array<std::uint16_t,3> color{p.r,p.g,p.b};
                for(unsigned c=0;c<3;++c){
                    const auto value=(static_cast<std::uint64_t>(color[c])*p.a+
                        65535ull*(65535u-p.a)+32767u)/65535u;
                    rgb[i*3+c]=static_cast<std::byte>((value+128u)/257u);
                }
            }
            auto embedding=normalize_feature(model.infer_rgb({page.width,page.height,rgb},stop));
            if(embedding.size()!=result.key.dimensions)throw std::runtime_error("Semantic model dimension mismatch");
            result.features.push_back(std::move(embedding));
        });
    if(result.features.size()!=result.sequence.frames.size()||stop.stop_requested())
        throw std::runtime_error("Incomplete sequence semantic observation");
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
