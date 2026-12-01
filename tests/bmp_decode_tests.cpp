#include "media/bmp_decode.hpp"
#include "media/private_workspace.hpp"
#include <chrono>
#include <array>
#include <fstream>
#include <thread>
#include <iostream>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid BMP accepted");}
void put(std::vector<std::byte>& b,std::size_t i,unsigned v,unsigned n){
    for(unsigned j=0;j<n;++j)b[i+j]=static_cast<std::byte>((v>>(8*j))&255u);
}
std::vector<std::byte> fixture(){
    std::vector<std::byte> b(70);
    put(b,0,0x4d42,2);put(b,2,70,4);put(b,10,54,4);put(b,14,40,4);
    put(b,18,2,4);put(b,22,2,4);put(b,26,1,2);put(b,28,24,2);put(b,34,16,4);
    // Bottom row: blue, white. Top row: red, green.
    put(b,54,255,1);put(b,57,0xffffff,3);put(b,64,255,1);put(b,66,255,1);
    return b;
}
#ifdef _WIN32
struct Workspace{
    std::filesystem::path path;
    Workspace(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        path=media::create_private_workspace(std::filesystem::temp_directory_path()/("media-bmp-"+std::to_string(seed)));
    }
    ~Workspace(){std::error_code ec;std::filesystem::remove_all(path,ec);}
};
#endif
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv){
#else
int main(){
#endif
    try{
        const auto b=fixture();
        std::vector<std::byte> pixels(12);
        const auto dims=media::decode_bmp_rgb(b,pixels);
        const std::vector<std::byte> expected{std::byte{255},std::byte{0},std::byte{0},
            std::byte{0},std::byte{255},std::byte{0},std::byte{0},std::byte{0},std::byte{255},
            std::byte{255},std::byte{255},std::byte{255}};
        require(dims.width==2&&dims.height==2&&dims.bytes==12&&pixels==expected,"Decoded pixel mismatch");
        for(std::size_t i=0;i<b.size();++i)
            rejects([&]{static_cast<void>(media::decode_bmp_rgb(std::span(b).first(i),pixels));});
        auto invalid=b;put(invalid,18,0x7fffffff,4);
        rejects([&]{static_cast<void>(media::decode_bmp_rgb(invalid,pixels));});
        rejects([&]{static_cast<void>(media::decode_bmp_rgb(b,std::span(pixels).first(11)));});
#ifdef _WIN32
        require(argc==3,"Missing worker paths");
        Workspace workspace;
        const auto exe=std::filesystem::path(argv[1]);
        const auto fp=media::fingerprint(exe);
        const media::ArtifactExpectation artifact{fp.identity.size,fp.sha256};
        require(SetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",L"fixture-only")!=FALSE,"Set environment fixture");
        const auto image=media::decode_bmp_in_worker(exe,artifact,workspace.path,b,12);
        require(SetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",nullptr)!=FALSE,"Clear environment fixture");
        require(image.rgb==expected&&image.dimensions.width==2,"IPC pixel mismatch");
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,invalid,12));});
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,b,11));});
        const auto abnormal=std::filesystem::path(argv[2]);
        const auto abnormal_fp=media::fingerprint(abnormal);
        const media::ArtifactExpectation abnormal_artifact{abnormal_fp.identity.size,abnormal_fp.sha256};
        auto attempt=[&](unsigned mode,media::WorkerLimits limits={},std::stop_token stop={}){
            const std::array input{static_cast<std::byte>(mode)};
            return media::decode_bmp_in_worker(abnormal,abnormal_artifact,workspace.path,input,12,limits,stop);
        };
        for(unsigned mode:{1u,2u,4u,5u,6u})rejects([&]{static_cast<void>(attempt(mode));});
        media::WorkerLimits short_limit{};short_limit.timeout_ms=500;
        bool timeout_after_ready=false;
        try{static_cast<void>(attempt(3,short_limit));}
        catch(const std::runtime_error& e){timeout_after_ready=std::string_view(e.what())=="Decoder timed out after initialization";}
        require(timeout_after_ready,"Worker did not reach the intentional timeout checkpoint");
        std::stop_source stop;
        std::jthread cancel([&]{std::this_thread::sleep_for(std::chrono::milliseconds(100));stop.request_stop();});
        bool cancelled=false;
        try{static_cast<void>(attempt(3,{},stop.get_token()));}catch(const media::Cancelled&){cancelled=true;}
        cancel.join();require(cancelled,"Worker cancellation not observed");
        const auto sentinel=workspace.path/"sentinel.txt";
        {std::ofstream out(sentinel);out<<"unchanged";}
        const auto before=media::fingerprint(sentinel);
        require(attempt(7).rgb.size()==3,"Low integrity write denial fixture failed");
        require(media::fingerprint(sentinel).sha256==before.sha256,"Workspace sentinel changed");
        require(media::decode_bmp_in_worker(exe,artifact,workspace.path,b,12).rgb==expected,
            "Normal decoder failed after abnormal workers");
#endif
        std::cout<<"Bounded BMP decoding tests passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
