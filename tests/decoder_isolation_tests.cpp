#include "media/bmp_decode.hpp"
#include "media/private_workspace.hpp"
#include "media/binary_protocol.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
namespace {
void require(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
struct Workspace{
    std::filesystem::path path;
    Workspace(){path=media::create_private_workspace(std::filesystem::temp_directory_path()/
        ("media-isolation-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));}
    ~Workspace(){std::error_code e;std::filesystem::remove_all(path,e);}
};
struct Network {
    SOCKET socket_value=INVALID_SOCKET;
    Network(){WSADATA data{};require(WSAStartup(MAKEWORD(2,2),&data)==0,"WSAStartup fixture");}
    ~Network(){if(socket_value!=INVALID_SOCKET)closesocket(socket_value);WSACleanup();}
    unsigned listen_local(){
        socket_value=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        require(socket_value!=INVALID_SOCKET,"Create fixture listener");
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        require(bind(socket_value,reinterpret_cast<const sockaddr*>(&address),sizeof(address))==0,"Bind fixture listener");
        require(listen(socket_value,1)==0,"Listen fixture");
        int length=sizeof(address);
        require(getsockname(socket_value,reinterpret_cast<sockaddr*>(&address),&length)==0,"Read fixture port");
        // Independent positive control: the parent must be able to reach
        // this exact listening endpoint before the worker attempts it.
        const auto control=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        require(control!=INVALID_SOCKET,"Create parent control socket");
        const auto rc=connect(control,reinterpret_cast<const sockaddr*>(&address),sizeof(address));
        closesocket(control);
        require(rc==0,"Parent loopback positive control");
        const auto accepted=accept(socket_value,nullptr,nullptr);
        require(accepted!=INVALID_SOCKET,"Accept parent positive control");
        closesocket(accepted);
        return ntohs(address.sin_port);
    }
};
void put(std::vector<std::byte>& b,std::size_t offset,unsigned n,unsigned count){
    for(unsigned i=0;i<count;++i)b[offset+i]=static_cast<std::byte>((n>>(8*i))&255u);
}
media::ArtifactExpectation artifact(const std::filesystem::path& path){
    const auto fp=media::fingerprint(path);return {fp.identity.size,fp.sha256};
}
}
int wmain(int argc,wchar_t** argv){
    try{
        require(argc==3,"Usage: isolation-tests <decoder> <adversarial-worker>");
        Workspace workspace;
        const auto sentinel=workspace.path/"private-sentinel.txt";
        {std::ofstream out(sentinel);out<<"fixture confidential data";}
        {std::ifstream in(sentinel);std::string value;
            std::getline(in,value);require(value=="fixture confidential data","Parent private-read positive control");}
        const auto initial=media::fingerprint(sentinel);
        const std::filesystem::path abnormal=argv[2],normal=argv[1];
        media::WorkerLimits limits{256*1024*1024,15000,media::WorkerIsolation::app_container};
        const auto evidence=artifact(abnormal);
        const auto name=sentinel.native();
        std::vector<std::byte> read_request(1+name.size()*sizeof(wchar_t));
        read_request[0]=std::byte{8};
        std::memcpy(read_request.data()+1,name.data(),name.size()*sizeof(wchar_t));
        std::cout<<"[strict] private file read denial"<<std::endl;
        require(media::decode_bmp_in_worker(abnormal,evidence,workspace.path,read_request,12,limits).rgb.size()==3,
            "AppContainer private read denial");
        std::cout<<"[strict] parent loopback positive control"<<std::endl;
        Network network;
        const auto port=network.listen_local();
        std::array<std::byte,5> network_request{};network_request[0]=std::byte{9};
        media::wire_write(network_request,1,port);
        std::cout<<"[strict] worker loopback denial (exit 89 = probe timeout, not denial)"<<std::endl;
        require(media::decode_bmp_in_worker(abnormal,evidence,workspace.path,network_request,12,limits).rgb.size()==3,
            "AppContainer loopback denial");
        require(media::fingerprint(sentinel).sha256==initial.sha256,"Private sentinel changed");
        std::vector<std::byte> bmp(58);
        put(bmp,0,0x4d42,2);put(bmp,2,58,4);put(bmp,10,54,4);put(bmp,14,40,4);
        put(bmp,18,1,4);put(bmp,22,1,4);put(bmp,26,1,2);put(bmp,28,24,2);put(bmp,34,4,4);
        bmp[56]=std::byte{255};
        std::cout<<"[strict] production BMP decoder"<<std::endl;
        const auto decoded=media::decode_bmp_in_worker(normal,artifact(normal),workspace.path,bmp,3,limits);
        require(decoded.rgb==std::vector<std::byte>{std::byte{255},std::byte{0},std::byte{0}},"Isolated real decoder failed");
        std::cout<<"[strict] intentional worker crash"<<std::endl;
        const std::array crash_request{std::byte{4}};
        bool crashed=false;
        try{static_cast<void>(media::decode_bmp_in_worker(abnormal,evidence,workspace.path,crash_request,12,limits));}
        catch(const std::runtime_error& error){crashed=std::string_view(error.what())=="Decoder exited with code 78";}
        require(crashed,"Intentional strict worker termination did not reach crash checkpoint");
        std::cout<<"[strict] decode after worker crash"<<std::endl;
        require(media::decode_bmp_in_worker(normal,artifact(normal),workspace.path,bmp,3,limits).rgb==decoded.rgb,
            "Strict decoder recovery after worker crash");
        std::cout<<"AppContainer private read and loopback denial, real BMP decode and crash recovery passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
