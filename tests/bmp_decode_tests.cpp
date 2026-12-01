#include "media/bmp_decode.hpp"
#include "media/private_workspace.hpp"
#include <chrono>
#include <array>
#include <fstream>
#include <thread>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <algorithm>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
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
std::vector<std::byte> from_hex(std::string_view value){
    const auto digit=[](char c)->unsigned{
        if(c>='0'&&c<='9')return static_cast<unsigned>(c-'0');
        if(c>='a'&&c<='f')return static_cast<unsigned>(c-'a'+10);
        throw std::invalid_argument("Invalid test fixture hex");
    };
    require(value.size()%2==0,"Invalid fixture length");
    std::vector<std::byte> result;
    for(std::size_t i=0;i<value.size();i+=2)result.push_back(static_cast<std::byte>(digit(value[i])*16+digit(value[i+1])));
    return result;
}
struct Winsock {
    Winsock(){WSADATA data{};require(WSAStartup(MAKEWORD(2,2),&data)==0,"Initialize loopback fixture");}
    ~Winsock(){WSACleanup();}
};
struct Socket {
    SOCKET value=INVALID_SOCKET;
    ~Socket(){if(value!=INVALID_SOCKET)closesocket(value);}
};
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
        require(argc==3||(argc==4&&std::wstring_view(argv[3])==L"--appcontainer"),"Missing worker paths");
        const bool qualify_container=argc==4;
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
        const auto png=from_hex("89504e470d0a1a0a0000000d4948445200000010000000100802000000909168360000001949444154789c63d4a838c1400a602249f5a886510d434a03007f5c0188117a00f40000000049454e44ae426082");
        const auto jpeg=from_hex("ffd8ffe000104a46494600010100000100010000ffdb00430002010101010102010101020202020204030202020205040403"
            "04060506060605060606070908060709070606080b08090a0a0a0a0a06080b0c0b0a0c090a0a0affdb004301020202020202"
            "050303050a0706070a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a"
            "0a0a0a0a0a0a0a0a0a0a0a0affc00011080010001003012200021101031101ffc4001f000001050101010101010000000000"
            "0000000102030405060708090a0bffc400b5100002010303020403050504040000017d010203000411051221314106135161"
            "07227114328191a1082342b1c11552d1f02433627282090a161718191a25262728292a3435363738393a434445464748494a"
            "535455565758595a636465666768696a737475767778797a838485868788898a92939495969798999aa2a3a4a5a6a7a8a9aa"
            "b2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6d7d8d9dae1e2e3e4e5e6e7e8e9eaf1f2f3f4f5f6f7f8f9faffc400"
            "1f0100030101010101010101010000000000000102030405060708090a0bffc400b511000201020404030407050404000102"
            "77000102031104052131061241510761711322328108144291a1b1c109233352f0156272d10a162434e125f11718191a2627"
            "28292a35363738393a434445464748494a535455565758595a636465666768696a737475767778797a82838485868788898a"
            "92939495969798999aa2a3a4a5a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6d7d8d9dae2e3e4e5e6"
            "e7e8e9eaf2f3f4f5f6f7f8f9faffda000c03010002110311003f00f23a28a2bfb50fe433ffd9");
        for(const auto* encoded:{&png,&jpeg}){
            const auto decoded=media::decode_bmp_in_worker(exe,artifact,workspace.path,*encoded,768);
            require(decoded.dimensions.width==16&&decoded.dimensions.height==16&&decoded.rgb.size()==768,
                "PNG/JPEG geometry mismatch");
            const std::array<int,3> color{40,120,200};
            for(std::size_t i=0;i<decoded.rgb.size();++i){
                const auto value=static_cast<int>(std::to_integer<unsigned>(decoded.rgb[i]));
                const auto expected_color=color[i%3];
                require(value>=expected_color-3&&value<=expected_color+3,"PNG/JPEG pixel mismatch");
            }
            rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,*encoded,767));});
        }
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,std::span(png).first(8),768));});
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
        if(qualify_container){
            media::WorkerLimits strict{};
            strict.isolation=media::WorkerIsolation::app_container;
            require(media::decode_bmp_in_worker(exe,artifact,workspace.path,b,12,strict).rgb==expected,
                "AppContainer decoder did not return correct pixels");
            // Positive controls: prove that the target file and loopback
            // service are actually reachable outside the restricted identity.
            {std::ifstream in(sentinel);std::string value;in>>value;require(value=="unchanged","Read control failed");}
            Winsock winsock;
            Socket listener{socket(AF_INET,SOCK_STREAM,IPPROTO_TCP)};
            require(listener.value!=INVALID_SOCKET,"Create loopback listener");
            sockaddr_in endpoint{};
            endpoint.sin_family=AF_INET;endpoint.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            require(bind(listener.value,reinterpret_cast<const sockaddr*>(&endpoint),sizeof(endpoint))==0&&
                listen(listener.value,4)==0,"Bind loopback listener");
            int endpoint_size=sizeof(endpoint);
            require(getsockname(listener.value,reinterpret_cast<sockaddr*>(&endpoint),&endpoint_size)==0,
                "Read loopback fixture port");
            Socket control{socket(AF_INET,SOCK_STREAM,IPPROTO_TCP)};
            require(control.value!=INVALID_SOCKET&&
                connect(control.value,reinterpret_cast<const sockaddr*>(&endpoint),sizeof(endpoint))==0,
                "Parent network positive control failed");
            Socket accepted{accept(listener.value,nullptr,nullptr)};
            require(accepted.value!=INVALID_SOCKET,"Accept parent network control");
            const auto port=ntohs(endpoint.sin_port);
            const auto path=sentinel.native();
            const auto path_bytes=std::as_bytes(std::span(path.data(),path.size()));
            std::vector<std::byte> request{std::byte{8},static_cast<std::byte>(port&255u),
                static_cast<std::byte>(port>>8)};
            request.insert(request.end(),path_bytes.begin(),path_bytes.end());
            require(media::decode_bmp_in_worker(abnormal,abnormal_artifact,workspace.path,request,12,strict).rgb.size()==3,
                "AppContainer read or loopback denial was not independently established");
            require(media::fingerprint(sentinel).sha256==before.sha256,"Isolation sentinel changed");
            rejects([&]{static_cast<void>(attempt(4,strict));});
            require(media::decode_bmp_in_worker(exe,artifact,workspace.path,b,12,strict).rgb==expected,
                "AppContainer recovery after worker crash failed");
        }
#endif
        std::cout<<"Bounded BMP decoding tests passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
