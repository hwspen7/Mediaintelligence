#include "audio_processing/audio_intelligence.hpp"
#include "system_security/private_workspace.hpp"
#include <chrono>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <string>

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
        require(argc==3,"Usage: audio-runtime-tests <worker> <fixture-directory>");
        const std::filesystem::path worker=argv[1],fixtures=argv[2];
        struct Fixture{const char* filename;const char* sha256;bool lossy;};
        constexpr std::array cases{
            Fixture{"stereo-tone.flac","c43cb3184935686387ceb0b7622d1e1f4df1dd64dab58aec1685ce7407aec714",false},
            Fixture{"stereo-tone-24.wav","7b8b696e60afb0df04757402f1e81487c40013b0a4a68d27e085f8afbbbaf31f",false},
            Fixture{"stereo-tone-float.wav","68343819e5ae368e828d2861a126e8e50d04e9c737e23aa570c24dcb1675e6de",false},
            Fixture{"stereo-tone.mp3","bc6524e81b3bae8406b8c52bf90e454fe4c1ffafb5ac5625ab978d95ff5c68d2",true},
            Fixture{"stereo-tone.m4a","c051c63041542843d208076bbddee5ce3e496a509ca5d12ecfebb121353decb9",true}
        };
        const auto worker_fp=media::fingerprint(worker);
        const media::ArtifactExpectation artifact{worker_fp.identity.size,worker_fp.sha256};
        Workspace workspace;
        const media::WorkerLimits limits{256*1024*1024,30000,media::WorkerIsolation::app_container};
        for(const auto& item:cases){
            const auto source=fixtures/item.filename;
            const auto before=media::fingerprint(source);
            require(before.sha256==item.sha256,"Unexpected audio fixture digest");
            const auto both=media::observe_audio(worker,artifact,workspace.path,source,limits);
            const auto first=media::observe_audio(worker,artifact,workspace.path,source,limits,{},1);
            const auto second=media::observe_audio(worker,artifact,workspace.path,source,limits,{},2);
            require(both.source_rate==48000&&both.channels==2&&!both.frames.empty(),
                "Audio geometry or decode missing");
            // The digest-pinned MP3 contains 86 MPEG-1 Layer III frames of
            // 1152 samples, including the Info header; its gapless metadata
            // describes 85 audio frames minus 576 delay and 1344 padding.
            // The M4A edit list exposes 96000 samples, mdhd declares 97024,
            // and its 95 AAC access units can expand to 97280 decoded samples.
            // Windows decoders may expose encoded padding instead of the
            // presentation timeline. Never allow an unbounded tolerance.
            const std::string_view name=item.filename;
            const std::uint64_t max_frames=name=="stereo-tone.mp3"?99072u:
                name=="stereo-tone.m4a"?97280u:96000u;
            if(both.input_frames<96000||both.input_frames>max_frames)
                throw std::runtime_error(std::string(item.filename)+" duration oracle mismatch: "+
                    std::to_string(both.input_frames)+" samples, expected [96000,"+
                    std::to_string(max_frames)+"]");
            require(first.source_rate==48000&&second.source_rate==48000&&first.channels==1&&second.channels==1&&
                first.input_frames==both.input_frames&&second.input_frames==both.input_frames,
                "Selected audio channel or timeline mismatch");
            require(both.rms>.07&&both.rms<.11&&first.rms>.07&&second.rms>.07&&
                std::abs(first.rms-second.rms)<.01,"Independent PCM amplitude oracle mismatch");
            const auto repeated=media::observe_audio(worker,artifact,workspace.path,source,limits);
            require(repeated.frames.size()==both.frames.size()&&repeated.rms==both.rms,
                "Repeat audio decode changed");
            require(media::fingerprint(source).sha256==before.sha256,"Audio source changed");
            std::cout<<item.filename<<" native decode passed.\n";
        }
        const auto corrupt=workspace.path/"corrupt.flac";
        {std::ofstream out(corrupt,std::ios::binary);out<<"fLaCinvalid";}
        bool rejected=false;
        try{static_cast<void>(media::observe_audio(worker,artifact,workspace.path,corrupt,limits));}
        catch(const std::exception&){rejected=true;}
        require(rejected,"Malformed FLAC accepted");
        std::cout<<"Native audio codec matrix, stereo channel selection and failure recovery passed.\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
