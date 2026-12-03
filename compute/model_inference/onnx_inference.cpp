#include "model_inference/onnx_inference.hpp"
#include "execution_runtime/resource_budget.hpp"
#include "image_processing/image_intelligence.hpp"
#include "system_security/private_workspace.hpp"
#include "similarity_search/workspace_index.hpp"
#include <onnxruntime_cxx_api.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <mutex>
namespace media {
namespace {
constexpr std::size_t input_count=3*224*224;
ResourceBudget& model_buffer_budget(){static ResourceBudget budget(256ull*1024*1024);return budget;}
std::vector<std::byte> load_verified(const std::filesystem::path& path,const ArtifactExpectation& expected){
    if(!expected.bytes||expected.bytes>128ull*1024*1024)
        throw std::invalid_argument("Model size exceeds policy");
    FileReader reader(path);
    const auto identity=reader.identity();
    if(identity.size!=expected.bytes)throw std::runtime_error("Model size mismatch");
    std::vector<std::byte> bytes(static_cast<std::size_t>(identity.size));
    std::size_t read{};
    while(read<bytes.size()){
        const auto count=reader.read(std::span(bytes).subspan(read));
        if(!count)throw std::runtime_error("Incomplete model read");
        read+=count;
    }
    if(reader.identity()!=identity||sha256_bytes(bytes)!=expected.sha256)
        throw std::runtime_error("Model digest or identity mismatch");
    return bytes;
}
Ort::SessionOptions options(unsigned threads){
    if(!threads||threads>16)throw std::invalid_argument("Invalid inference thread count");
    Ort::SessionOptions result;
    result.SetIntraOpNumThreads(static_cast<int>(threads));
    result.SetInterOpNumThreads(1);
    result.SetExecutionMode(ORT_SEQUENTIAL);
    result.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_DISABLE_ALL);
    result.DisableMemPattern();
    return result;
}
void require_tensor(const Ort::TypeInfo& info,const std::vector<std::int64_t>& shape){
    if(info.GetONNXType()!=ONNX_TYPE_TENSOR)throw std::runtime_error("Unexpected model tensor type");
    const auto tensor=info.GetTensorTypeAndShapeInfo();
    if(tensor.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT||tensor.GetShape()!=shape)
        throw std::runtime_error("Unexpected model tensor contract");
}
}
struct CpuEmbeddingModel::State {
    FeatureKey key;
    ResourceBudget::Lease reservation;
    std::vector<std::byte> bytes;
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING,"media-intelligence"};
    Ort::Session session{nullptr};
    std::string input,output;
    std::mutex lock;
    State(const std::filesystem::path& path,const ArtifactExpectation& expected,std::size_t dim,unsigned threads):
        key{expected.sha256,"rgb224-nchw-reference-pool",dim}{
        validate_feature_key(key);
        if(dim!=576&&dim!=960&&dim!=512&&dim!=768)throw std::invalid_argument("Unsupported embedding dimensions");
        auto config=options(threads);
        if(!expected.bytes||expected.bytes>128ull*1024*1024)throw std::invalid_argument("Invalid model extent");
        reservation=model_buffer_budget().acquire_now(static_cast<std::size_t>(expected.bytes));
        bytes=load_verified(path,expected);
        session=Ort::Session(env,bytes.data(),bytes.size(),config);
        if(session.GetInputCount()!=1||session.GetOutputCount()!=1)
            throw std::runtime_error("Expected a single input and output");
        require_tensor(session.GetInputTypeInfo(0),{1,3,224,224});
        require_tensor(session.GetOutputTypeInfo(0),{1,static_cast<std::int64_t>(dim)});
        Ort::AllocatorWithDefaultOptions allocator;
        input=session.GetInputNameAllocated(0,allocator).get();
        output=session.GetOutputNameAllocated(0,allocator).get();
        if(input!="image"||output!="embedding")throw std::runtime_error("Unexpected model I/O names");
    }
};
CpuEmbeddingModel::CpuEmbeddingModel(const std::filesystem::path& model,const ArtifactExpectation& expected,
    std::size_t dimensions,unsigned threads):state_(std::make_unique<State>(model,expected,dimensions,threads)){}
CpuEmbeddingModel::~CpuEmbeddingModel()=default;
FeatureKey CpuEmbeddingModel::feature_key() const{return state_->key;}
std::vector<float> CpuEmbeddingModel::infer(std::span<const float> input){
    if(input.size()!=input_count)throw std::invalid_argument("Unexpected image tensor length");
    for(float x:input)if(!std::isfinite(x)||std::abs(x)>100)throw std::invalid_argument("Invalid input tensor");
    std::lock_guard guard(state_->lock);
    auto budget=shared_buffer_budget().acquire_now(input_count*sizeof(float)+state_->key.dimensions*sizeof(float));
    std::vector<float> values(input.begin(),input.end());
    auto memory=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
    const std::array<std::int64_t,4> shape{1,3,224,224};
    auto tensor=Ort::Value::CreateTensor<float>(memory,values.data(),values.size(),shape.data(),shape.size());
    const char* names[]{state_->input.c_str()},*outputs[]{state_->output.c_str()};
    auto result=state_->session.Run(Ort::RunOptions{nullptr},names,&tensor,1,outputs,1);
    if(result.size()!=1||!result[0].IsTensor())throw std::runtime_error("Invalid inference output");
    const auto info=result[0].GetTensorTypeAndShapeInfo();
    if(info.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT||
       info.GetShape()!=std::vector<std::int64_t>{1,static_cast<std::int64_t>(state_->key.dimensions)})
        throw std::runtime_error("Inference output shape mismatch");
    const auto* data=result[0].GetTensorData<float>();
    std::vector<float> embedding(data,data+state_->key.dimensions);
    // Validate finite nonzero output, but retain unnormalized values for parity.
    static_cast<void>(normalize_feature(embedding));
    return embedding;
}

FeatureKey CpuEmbeddingModel::rgb_feature_key() const{
    auto result=feature_key();
    result.preprocessing=embedding_preprocessing;
    return result;
}
std::vector<float> CpuEmbeddingModel::infer_rgb(RgbView image,std::stop_token stop){
    if(stop.stop_requested())throw Cancelled{};
    auto input=preprocess_embedding(image,stop);
    auto result=infer(input);
    if(stop.stop_requested())throw Cancelled{};
    return result;
}
EmbeddingObservation observe_embedding(CpuEmbeddingModel& model,
    const std::filesystem::path& workspace,const std::filesystem::path& source,
    const std::filesystem::path& worker,const ArtifactExpectation& artifact,std::stop_token stop,WorkerLimits limits,CpuEmbeddingModel* secondary){
    const auto layout=open_workspace_layout(workspace);
    const auto settings=load_workspace_settings(workspace).value;
    EmbeddingObservation result;
    result.key=model.rgb_feature_key();
    if(secondary){
        result.secondary_key=secondary->rgb_feature_key();
        if(result.secondary_key==result.key)throw std::invalid_argument("Secondary model must be distinct");
    }
    visit_image_pixels(workspace,source,worker,artifact,[&](RgbView view,const std::string& source_digest,const std::string& pixel_digest){
        result.source_sha256=source_digest;result.pixel_sha256=pixel_digest;result.sample_domain=view.sample_domain;result.alpha=view.alpha;
        result.spatial=describe_image(view,stop);
        result.detail=describe_detail(view,stop);
        result.perceptual=perceptual_image(result.detail);
        result.local=describe_local(view,stop);
        std::string feature_digest=pixel_digest;
        if(!view.native_embedding_input.empty()){
            auto tensor=std::vector<float>(view.native_embedding_input.begin(),view.native_embedding_input.end());
            feature_digest=sha256_bytes(std::as_writable_bytes(std::span(tensor)));
        }
        FingerprintCache cache(layout.cache/"embedding.sqlite",DatabaseOpenPolicy::trusted_shared);
        static_cast<void>(cache.set_database_page_limit(settings.database_pages));
        const auto observe=[&](CpuEmbeddingModel& selected,FeatureKey key,std::vector<float>& values,bool& hit){
            // Geometry is a cache namespace, not an embedding compatibility key.
            key.preprocessing+="-"+std::to_string(view.width)+"x"+std::to_string(view.height);
            if(!view.native_embedding_input.empty())key.preprocessing+="-native-tensor";
            if(auto cached=cache.load_feature(feature_digest,key)){
                const auto normalized=normalize_feature(*cached);
                double error{};
                for(std::size_t i=0;i<cached->size();++i)
                    error=std::max(error,std::abs(static_cast<double>((*cached)[i])-normalized[i]));
                if(error>1e-6)throw std::runtime_error("Cached embedding is not normalized");
                values=std::move(*cached);hit=true;
            }else{
                values=normalize_feature(selected.infer_rgb(view,stop));
                const std::array records{FeatureRecord{feature_digest,values}};
                cache.store_features(key,records,64ull*1024*1024,stop);
            }
        };
        observe(model,result.key,result.values,result.cache_hit);
        if(secondary)observe(*secondary,result.secondary_key,result.secondary_values,result.secondary_cache_hit);
    },stop,limits,false,true);
    return result;
}
}
