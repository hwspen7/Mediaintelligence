#include "image_processing/bmp_decode.hpp"
#include "system_security/private_workspace.hpp"
#include "system_security/path_policy.hpp"
#include "execution_runtime/binary_protocol.hpp"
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
#include <tlhelp32.h>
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
        return ntohs(address.sin_port);
    }
    bool pending(long milliseconds){
        fd_set readable;
        FD_ZERO(&readable);FD_SET(socket_value,&readable);
        timeval wait{milliseconds/1000,(milliseconds%1000)*1000};
        const auto ready=select(0,&readable,nullptr,nullptr,&wait);
        require(ready!=SOCKET_ERROR,"Check fixture listener");
        return ready>0;
    }
    void consume_connection(){
        require(pending(3000),"Expected connection did not reach fixture listener");
        const auto accepted=accept(socket_value,nullptr,nullptr);
        require(accepted!=INVALID_SOCKET,"Accept fixture connection");
        closesocket(accepted);
    }
    void positive_control(unsigned port){
        sockaddr_in address{};address.sin_family=AF_INET;
        address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        address.sin_port=htons(static_cast<u_short>(port));
        const auto control=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        require(control!=INVALID_SOCKET,"Create parent control socket");
        const auto rc=connect(control,reinterpret_cast<const sockaddr*>(&address),sizeof(address));
        closesocket(control);
        require(rc==0,"Parent loopback positive control");
        consume_connection();
    }
};
void put(std::vector<std::byte>& b,std::size_t offset,unsigned n,unsigned count){
    for(unsigned i=0;i<count;++i)b[offset+i]=static_cast<std::byte>((n>>(8*i))&255u);
}
media::ArtifactExpectation artifact(const std::filesystem::path& path){
    const auto fp=media::fingerprint(path);return {fp.identity.size,fp.sha256};
}
struct ProcessHandle {
    HANDLE value{};
    ~ProcessHandle(){if(value&&value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
};
unsigned leases(const std::filesystem::path& workspace){
    unsigned count{};
    for(const auto& e:std::filesystem::directory_iterator(std::filesystem::path(media::win32_file_path(workspace))))
        if(e.path().filename().native().ends_with(L".profile-lease"))++count;
    return count;
}
HANDLE find_decoder(DWORD parent){
    ProcessHandle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0)};
    require(snapshot.value!=INVALID_HANDLE_VALUE,"Create process snapshot");
    PROCESSENTRY32W entry{};entry.dwSize=sizeof(entry);
    if(Process32FirstW(snapshot.value,&entry))do{
        if(entry.th32ParentProcessID==parent&&std::wstring_view(entry.szExeFile)==L"media-decoder.exe"){
            const auto process=OpenProcess(SYNCHRONIZE,FALSE,entry.th32ProcessID);
            if(process)return process;
        }
    }while(Process32NextW(snapshot.value,&entry));
    return nullptr;
}
void crash_controller(const std::filesystem::path& self,const std::filesystem::path& workspace,
    const std::filesystem::path& abnormal){
    const auto quote=[](const std::filesystem::path& p){return L"\""+p.native()+L"\"";};
    auto command=quote(self)+L" --crash-controller "+quote(workspace)+L" "+quote(abnormal);
    STARTUPINFOW startup{};startup.cb=sizeof(startup);
    PROCESS_INFORMATION info{};
    require(CreateProcessW(self.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
        nullptr,nullptr,&startup,&info)!=FALSE,"Launch crash-test controller");
    ProcessHandle parent{info.hProcess},thread{info.hThread},decoder;
    struct Cleanup{HANDLE p;~Cleanup(){
        if(WaitForSingleObject(p,0)!=WAIT_OBJECT_0){
            TerminateProcess(p,99);WaitForSingleObject(p,5000);
        }
    }} cleanup{parent.value};
    for(unsigned i=0;i<200&&!decoder.value;++i){
        require(WaitForSingleObject(parent.value,0)==WAIT_TIMEOUT,"Crash controller exited too early");
        decoder.value=find_decoder(info.dwProcessId);
        if(!decoder.value)Sleep(50);
    }
    require(decoder.value&&leases(workspace)==1,"Live decoder/profile lease not observed");
    require(TerminateProcess(parent.value,99)!=FALSE,"Terminate crash controller");
    require(WaitForSingleObject(parent.value,5000)==WAIT_OBJECT_0,"Controller did not exit");
    require(WaitForSingleObject(decoder.value,5000)==WAIT_OBJECT_0,"Decoder survived controller crash");
    require(leases(workspace)==1,"Expected persistent recovery lease after controller crash");
}
}
int wmain(int argc,wchar_t** argv){
    try{
        if(argc==4&&std::wstring_view(argv[1])==L"--crash-controller"){
            const std::filesystem::path worker=argv[3];
            const std::array sleep_request{std::byte{3}};
            static_cast<void>(media::decode_bmp_in_worker(worker,artifact(worker),argv[2],sleep_request,12,
                {256*1024*1024,60000,media::WorkerIsolation::app_container}));
            return 2;
        }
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
        std::cout<<"[strict] private file write denial"<<std::endl;
        read_request[0]=std::byte{10};
        require(media::decode_bmp_in_worker(abnormal,evidence,workspace.path,read_request,12,limits).rgb.size()==3,
            "AppContainer private write denial");
        std::cout<<"[strict] child process denial"<<std::endl;
        const std::array child_request{std::byte{11}};
        require(media::decode_bmp_in_worker(abnormal,evidence,workspace.path,child_request,12,limits).rgb.size()==3,
            "AppContainer child process denial");
        std::cout<<"[strict] parent environment isolation"<<std::endl;
        struct EnvironmentGuard {
            std::wstring previous;
            bool existed{};
            EnvironmentGuard(){
                const auto size=GetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",nullptr,0);
                if(size){
                    previous.resize(size);
                    const auto n=GetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",previous.data(),size);
                    require(n<size,"Read original environment fixture");
                    previous.resize(n);existed=true;
                }else existed=GetLastError()!=ERROR_ENVVAR_NOT_FOUND;
                require(SetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",L"synthetic-test-secret")!=FALSE,
                    "Set environment fixture");
            }
            ~EnvironmentGuard(){SetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",existed?previous.c_str():nullptr);}
        };
        {
            EnvironmentGuard env;
            const std::array env_request{std::byte{12}};
            require(media::decode_bmp_in_worker(abnormal,evidence,workspace.path,env_request,12,limits).rgb.size()==3,
                "AppContainer inherited private environment");
        }
        std::cout<<"[strict] parent loopback positive control"<<std::endl;
        Network network;
        const auto port=network.listen_local();
        network.positive_control(port);
        std::array<std::byte,5> network_request{};network_request[0]=std::byte{9};
        media::wire_write(network_request,1,port);
        // Exercise the identical digest-pinned probe without AppContainer.
        // This guards against a broken probe or an unavailable endpoint.
        auto control_limits=limits;
        control_limits.isolation=media::WorkerIsolation::restricted_token;
        std::cout<<"[strict] restricted worker network positive control"<<std::endl;
        const auto connected=media::decode_bmp_in_worker(abnormal,evidence,workspace.path,network_request,12,control_limits);
        require(connected.rgb==std::vector<std::byte>{std::byte{3},std::byte{0},std::byte{0}},
            "Restricted worker could not establish the control connection");
        network.consume_connection();
        require(!network.pending(0),"Unexpected queued connection before strict probe");
        std::cout<<"[strict] no-capability AppContainer loopback probe"<<std::endl;
        // The production launcher independently verifies the actual token,
        // expected unique AppContainer SID and zero capabilities before resume.
        const auto blocked=media::decode_bmp_in_worker(abnormal,evidence,workspace.path,network_request,12,limits);
        const auto denied=std::vector<std::byte>{std::byte{1},std::byte{0},std::byte{0}};
        const auto silent_drop=std::vector<std::byte>{std::byte{2},std::byte{0},std::byte{0}};
        require(blocked.rgb==denied||blocked.rgb==silent_drop,"AppContainer network connection was not blocked");
        require(!network.pending(500),"AppContainer connection reached fixture listener");
        std::cout<<"[strict] network outcome: "<<(blocked.rgb==denied?"WSAEACCES":"bounded silent drop")<<std::endl;
        network.positive_control(port);
        require(!network.pending(0),"Unexpected queued connection after positive control");
        require(media::fingerprint(sentinel).sha256==initial.sha256,"Private sentinel changed");
        std::vector<std::byte> bmp(58);
        put(bmp,0,0x4d42,2);put(bmp,2,58,4);put(bmp,10,54,4);put(bmp,14,40,4);
        put(bmp,18,1,4);put(bmp,22,1,4);put(bmp,26,1,2);put(bmp,28,24,2);put(bmp,34,4,4);
        bmp[56]=std::byte{255};
        std::cout<<"[strict] production BMP decoder"<<std::endl;
        const auto decoded=media::decode_bmp_in_worker(normal,artifact(normal),workspace.path,bmp,3,limits);
        require(decoded.rgb==std::vector<std::byte>{std::byte{255},std::byte{0},std::byte{0}},"Isolated real decoder failed");
        // Reproduce a real recovery lease longer than MAX_PATH without
        // registry changes, shortened scratch paths, or disabling isolation.
        auto deep=workspace.path;
        while(deep.native().size()<290){
            deep/=L"nested-qualification-directory-0123456789";
            deep=media::create_private_workspace(deep);
        }
        require(deep.native().size()>260,"Long workspace fixture");
        require(media::decode_bmp_in_worker(normal,artifact(normal),deep,bmp,3,limits).rgb==decoded.rgb,
            "Extended workspace isolated decoder failed");
        require(leases(deep)==0,"Extended workspace profile lease leaked");
        std::cout<<"[strict] intentional worker crash"<<std::endl;
        const std::array crash_request{std::byte{4}};
        bool crashed=false;
        try{static_cast<void>(media::decode_bmp_in_worker(abnormal,evidence,workspace.path,crash_request,12,limits));}
        catch(const std::runtime_error& error){crashed=std::string_view(error.what())=="Decoder exited with code 78";}
        require(crashed,"Intentional strict worker termination did not reach crash checkpoint");
        std::cout<<"[strict] decode after worker crash"<<std::endl;
        require(media::decode_bmp_in_worker(normal,artifact(normal),workspace.path,bmp,3,limits).rgb==decoded.rgb,
            "Strict decoder recovery after worker crash");
        require(leases(workspace.path)==0,"Normal profile lease leaked");
        std::cout<<"[strict] controller crash and persistent profile recovery"<<std::endl;
        crash_controller(std::filesystem::absolute(argv[0]),workspace.path,std::filesystem::absolute(abnormal));
        require(media::decode_bmp_in_worker(normal,artifact(normal),workspace.path,bmp,3,limits).rgb==decoded.rgb,
            "Recovery decode after controller crash");
        require(leases(workspace.path)==0,"Stale profile lease not recovered");
        std::cout<<"AppContainer private read and loopback denial, real BMP decode and crash recovery passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
