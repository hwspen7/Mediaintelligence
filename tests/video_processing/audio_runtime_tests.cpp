#include "audio_processing/audio_intelligence.hpp"
#include "system_security/private_workspace.hpp"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
struct Workspace{
    std::filesystem::path path;
    Workspace(){path=media::create_private_workspace(std::filesystem::temp_directory_path()/
        ("media-native-audio-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));}
    ~Workspace(){std::error_code ignored;std::filesystem::remove_all(path,ignored);}
};
}
int wmain(int argc,wchar_t** argv){
    try{
        require(argc==3,"Usage: audio-runtime-tests <worker> <flac-fixture>");
        const std::filesystem::path worker=argv[1],source=argv[2];
        const auto worker_fp=media::fingerprint(worker),before=media::fingerprint(source);
        require(before.sha256=="c43cb3184935686387ceb0b7622d1e1f4df1dd64dab58aec1685ce7407aec714",
            "Unexpected FLAC fixture digest");
        const media::ArtifactExpectation artifact{worker_fp.identity.size,worker_fp.sha256};
        Workspace workspace;
        const media::WorkerLimits limits{256*1024*1024,30000,media::WorkerIsolation::app_container};
        const auto both=media::observe_audio(worker,artifact,workspace.path,source,limits);
        const auto first=media::observe_audio(worker,artifact,workspace.path,source,limits,{},1);
        const auto second=media::observe_audio(worker,artifact,workspace.path,source,limits,{},2);
        require(both.source_rate==48000&&both.channels==2&&both.input_frames==96000&&!both.frames.empty(),
            "FLAC duration, geometry or decode missing");
        require(first.source_rate==48000&&second.source_rate==48000&&first.channels==1&&second.channels==1&&
            first.input_frames==both.input_frames&&second.input_frames==both.input_frames,
            "Selected FLAC channel or timeline mismatch");
        require(both.rms>.05&&both.rms<.12&&first.rms>.05&&second.rms>.05&&
            std::abs(first.rms-second.rms)<.01,"Independent PCM amplitude oracle mismatch");
        const auto repeated=media::observe_audio(worker,artifact,workspace.path,source,limits);
        require(repeated.frames.size()==both.frames.size()&&repeated.rms==both.rms,
            "Repeat FLAC decode changed");
        const auto corrupt=workspace.path/"corrupt.flac";
        {std::ofstream out(corrupt,std::ios::binary);out<<"fLaCinvalid";}
        bool rejected=false;
        try{static_cast<void>(media::observe_audio(worker,artifact,workspace.path,corrupt,limits));}
        catch(const std::exception&){rejected=true;}
        require(rejected,"Malformed FLAC accepted");
        require(media::fingerprint(source).sha256==before.sha256,"FLAC source changed");
        std::cout<<"Native FLAC decode, stereo channel selection and failure recovery passed.\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
