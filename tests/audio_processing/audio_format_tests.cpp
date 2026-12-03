#include "audio_processing/audio_intelligence.hpp"
#include "system_security/private_workspace.hpp"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>
#include <utility>
namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
struct Workspace{
    std::filesystem::path path;
    Workspace(){path=media::create_private_workspace(std::filesystem::temp_directory_path()/
        ("media-audio-formats-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));}
    ~Workspace(){std::error_code error;std::filesystem::remove_all(path,error);}
};
void write(const std::filesystem::path& path,const std::vector<unsigned char>& bytes){
    std::ofstream file(path,std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    file.close();require(static_cast<bool>(file),"Write audio fixture");
}
std::vector<unsigned char> hex(std::string_view text){
    const auto digit=[](char value)->unsigned{
        if(value>='0'&&value<='9')return static_cast<unsigned>(value-'0');
        if(value>='a'&&value<='f')return static_cast<unsigned>(value-'a'+10);
        throw std::invalid_argument("Fixture hex");
    };
    require(text.size()%2==0,"Fixture hex length");
    std::vector<unsigned char> result;
    for(std::size_t i=0;i<text.size();i+=2)result.push_back(static_cast<unsigned char>(digit(text[i])*16+digit(text[i+1])));
    return result;
}
std::vector<unsigned char> wav(){
    auto result=hex("52494646a43e000057415645666d74201000000001000100401f0000803e00000200100064617461803e0000");
    for(unsigned i=0;i<8000;++i){result.push_back(0);result.push_back(16);}
    return result;
}
}
int wmain(int argc,wchar_t** argv){
    try{
        require(argc==2,"Missing audio worker");
        Workspace workspace;
        const std::filesystem::path worker=argv[1];
        const auto fp=media::fingerprint(worker);
        const media::ArtifactExpectation artifact{fp.identity.size,fp.sha256};
        const media::WorkerLimits limits{256*1024*1024,30000,media::WorkerIsolation::app_container};
        // Independent encoded FLAC fixture: 8000 mono PCM samples, each 4096.
        const auto flac=hex("664c6143800000220240024000000b00000b01f400f000001f40af7cf9d8d3fc48e7d736453d45f78e18fff8240800ca0100114e07fff8240801cd010011227ffff8240802c401001196f7fff8240803c3010011fa8ffff8240804d60100117fe2fff8240805d1010011139afff8240806d8010011a712fff8240807df010011cb6afff8240808f20100112dcdfff8240809f501001141b5fff824080afc010011f53dfff824080bfb0100119945fff824080cee0100111c28fff894080d03010011437d");
        for(const auto& fixture:{std::pair{std::filesystem::path("reference.wav"),wav()},
                                 std::pair{std::filesystem::path("reference.flac"),flac}}){
            const auto path=workspace.path/fixture.first;
            write(path,fixture.second);
            const auto before=media::fingerprint(path);
            std::cout<<"Checking "<<fixture.first.string()<<std::endl;
            const auto result=media::observe_audio(worker,artifact,workspace.path,path,limits);
            require(result.source_rate==8000&&result.channels==1&&result.input_frames==8000,"Decoded PCM geometry or duration");
            require(std::abs(result.rms-.125)<2e-6&&std::abs(result.peak_amplitude-.125)<2e-6,"Independent PCM amplitude oracle");
            require(result.clipped_samples==0,"Unexpected PCM clipping");
            require(media::fingerprint(path).sha256==before.sha256,"Audio source modified");
        }
#ifdef MEDIA_EXTENDED_CODECS
        // AIFF: 8000 Hz mono signed big-endian PCM, independent amplitude oracle.
        auto aiff=hex("464f524d00003eae41494646434f4d4d00000012000100001f400010400bfa0000000000000053534e4400003e880000000000000000");
        for(unsigned i=0;i<8000;++i){aiff.push_back(16);aiff.push_back(0);}
        const auto aiff_path=workspace.path/"reference.aiff";write(aiff_path,aiff);
        const auto decoded=media::observe_audio(worker,artifact,workspace.path,aiff_path,limits);
        require(decoded.source_rate==8000&&decoded.channels==1&&decoded.input_frames==8000,"AIFF PCM geometry");
        require(std::abs(decoded.rms-.125)<2e-6&&std::abs(decoded.peak_amplitude-.125)<2e-6,"AIFF amplitude oracle");
#endif
#ifdef MEDIA_EXTENDED_CODECS
        // One signed PCM24 LSB must survive the decoder and binary64 wire.
        auto pcm24=hex("52494646e45d000057415645666d74201000000001000100401f0000c05d00000300180064617461c05d0000");
        for(unsigned i=0;i<8000;++i){pcm24.push_back(1);pcm24.push_back(0);pcm24.push_back(0);}
        const auto pcm24_path=workspace.path/"quiet24.wav";write(pcm24_path,pcm24);
        const auto precise=media::observe_audio(worker,artifact,workspace.path,pcm24_path,limits);
        constexpr double amplitude=1./8388608.;
        require(precise.source_rate==8000&&precise.channels==1&&precise.input_frames==8000,"PCM24 geometry");
        require(precise.sample_domain==media::AudioSampleDomain::normalized_float64&&
            std::abs(precise.rms-amplitude)<1e-15&&std::abs(precise.peak_amplitude-amplitude)<1e-15,"PCM24 single-LSB worker precision");
        // IEEE float32 WAV, samples at 1.25. No saturation or fake normalization.
        auto floating=hex("52494646247d000057415645666d74201000000003000100401f0000007d00000400200064617461007d0000");
        for(unsigned i=0;i<8000;++i){floating.push_back(0);floating.push_back(0);floating.push_back(160);floating.push_back(63);}
        const auto float_path=workspace.path/"float32.wav";write(float_path,floating);
        const auto loud=media::observe_audio(worker,artifact,workspace.path,float_path,limits);
        require(loud.sample_domain==media::AudioSampleDomain::normalized_float64&&loud.input_frames==8000&&
            loud.rms==1.25&&loud.peak_amplitude==1.25&&loud.clipped_samples==8000,"Float32 full-scale overshoot preserved");
#endif
        const auto malformed=workspace.path/"malformed.flac";
        write(malformed,hex("664c6143000000220000000000000000"));
        bool rejected=false;
        try{static_cast<void>(media::observe_audio(worker,artifact,workspace.path,malformed,limits));}
        catch(const std::exception&){rejected=true;}
        require(rejected,"Malformed audio accepted");
        std::cout<<"Native audio format qualification passed.\n";return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
