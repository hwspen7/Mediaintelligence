#include "model_inference/model_manifest.hpp"
#include <iostream>
#include <stdexcept>
#include <fstream>
#include <chrono>
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid signature or artifact accepted");}
std::array<std::uint8_t,64> raw(std::string_view s){
    if(s.size()!=128)throw std::runtime_error("Bad fixture");
    std::array<std::uint8_t,64> out{};
    const auto digit=[](char c)->unsigned{return c<='9'?static_cast<unsigned>(c-'0'):static_cast<unsigned>(c-'a'+10);};
    for(std::size_t i=0;i<64;++i)out[i]=static_cast<std::uint8_t>(digit(s[2*i])*16+digit(s[2*i+1]));
    return out;
}
struct Fixture{
    std::filesystem::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        for(int i=0;i<100;++i){
            auto p=std::filesystem::temp_directory_path()/("media-signature-"+std::to_string(seed)+"-"+std::to_string(i));
            if(std::filesystem::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("Fixture unavailable");
    }
    ~Fixture(){std::error_code ec;std::filesystem::remove_all(path,ec);}
};
}
int main(){
    try{
        // Independently generated P-256 test fixture; not a production trust anchor.
        const auto key=raw("cdd1dfc5fea3848a190d991b1b3970e0b3fa7f9e6880b2941d7e6b2d4a8025dc57df509dddfa3606b937fbf0b0e9ee2187f3e7099f51f8ae0cb059f6239cfd0d");
        const media::ModelManifest manifest{{3,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
            "onnx-rgb",raw("8d7e173de5a139ebd0083783a45a85b974f4504092662caf8b84d0844dfde7975d18eaafe193d950dccef0d5defdd6dcf254aefdaac7e93f3af4df1b2ea9c630")};
        media::verify_model_manifest(manifest,key);
        auto changed=manifest;changed.profile="onnx-bgr";
        rejects([&]{media::verify_model_manifest(changed,key);});
        changed=manifest;changed.artifact.bytes=4;
        rejects([&]{media::verify_model_manifest(changed,key);});
        changed=manifest;changed.signature[0]^=1;
        rejects([&]{media::verify_model_manifest(changed,key);});
        rejects([&]{media::verify_model_manifest(manifest,{});});
        Fixture fixture;
        const auto model=fixture.path/"model.onnx";
        {std::ofstream out(model,std::ios::binary);out<<"abc";}
        require(media::verify_signed_model(model,manifest,key).sha256==manifest.artifact.sha256,
            "Signed model verification failed");
        {std::ofstream out(model,std::ios::binary);out<<"abd";}
        rejects([&]{static_cast<void>(media::verify_signed_model(model,manifest,key));});
        std::cout<<"Signed model manifest verification passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
