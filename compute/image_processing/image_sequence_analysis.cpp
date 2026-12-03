#include "image_processing/image_sequence_analysis.hpp"
#include "system_security/private_workspace.hpp"
#include "execution_runtime/resource_budget.hpp"

namespace media::sequence {
SequenceObservation observe_sequence(const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::filesystem::path& worker,
    const ArtifactExpectation& artifact,std::stop_token stop,WorkerLimits worker_limits,
    const std::function<void(const PageView&)>& visitor,bool managed){
    if(stop.stop_requested())throw Cancelled{};
    if(worker.empty()||artifact.sha256.empty()||worker_limits.isolation!=WorkerIsolation::app_container)
        throw std::invalid_argument("Trusted AppContainer worker required for sequence analysis");
    const auto layout=open_workspace_layout(workspace);
    FileReader reader(source);
    const auto identity=reader.identity();
    if(!identity.size||identity.size>bmp_ipc_limit)
        throw std::invalid_argument("Sequence source exceeds bounded IPC policy");
    // Account for encoded input/mapping, page mapping/copy, full-resolution
    // double luma plane and digest scratch. Admission is process-wide.
    static ResourceBudget budget(256ull*1024*1024);
    auto lease=budget.acquire_now(static_cast<std::size_t>(identity.size)*2+5*bmp_ipc_limit);
    std::vector<std::byte> input(static_cast<std::size_t>(identity.size));
    std::size_t offset=0;
    while(offset<input.size()){
        if(stop.stop_requested())throw Cancelled{};
        const auto n=reader.read(std::span(input).subspan(offset));
        if(!n||n>input.size()-offset)throw std::runtime_error("Incomplete sequence read");
        offset+=n;
    }
    if(reader.identity()!=identity)throw std::runtime_error("Sequence source changed during read");
    SequenceObservation result;
    result.source_sha256=sha256_bytes(input);
    result.summary=visit_in_worker(worker,artifact,layout.temporary,input,[&](const PageView& page){
        if(page.index!=result.frames.size())throw std::runtime_error("Sequence frame order changed");
        result.frames.push_back(analyze_frame(page,stop));
        if(visitor)visitor(page);
    },bmp_ipc_limit,worker_limits,stop,managed);
    if(stop.stop_requested())throw Cancelled{};
    if(reader.identity()!=identity||!audit_unchanged(source,{identity,result.source_sha256},stop)||
        result.frames.size()!=result.summary.frames)
        throw std::runtime_error("Sequence analysis incomplete or source changed");
    return result;
}
} // namespace media::sequence
