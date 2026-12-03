// Test-only worker. Never included in a release build.
#include "execution_runtime/binary_protocol.hpp"
#include <algorithm>
#include <charconv>
#include <string_view>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <cstring>
#include <vector>
#include <string>
namespace {
std::uintptr_t number(const char* value){
    std::string_view text(value);
    std::uintptr_t n{};
    const auto r=std::from_chars(text.data(),text.data()+text.size(),n);
    return r.ec==std::errc{}&&r.ptr==text.data()+text.size()?n:0;
}
struct View {void* p{};~View(){if(p)UnmapViewOfFile(p);}};
}
int main(int argc,char** argv){
    if(argc!=7)return 2;
    if(!SetEvent(reinterpret_cast<HANDLE>(number(argv[5]))))return 2;
    const auto input_size=number(argv[2]),output_size=number(argv[4]);
    if(!input_size||output_size<43)return 2;
    View in{MapViewOfFile(reinterpret_cast<HANDLE>(number(argv[1])),FILE_MAP_READ,0,0,input_size)};
    View out{MapViewOfFile(reinterpret_cast<HANDLE>(number(argv[3])),FILE_MAP_WRITE,0,0,output_size)};
    if(!in.p||!out.p)return 2;
    try{
        const auto request=media::open_frame({static_cast<const std::byte*>(in.p),input_size},media::bmp_request_kind);
        if(request.size()<=media::request_nonce_bytes)return 2;
        const auto mode=std::to_integer<unsigned>(request[media::request_nonce_bytes]);
        const auto args=request.subspan(media::request_nonce_bytes+1);
        if(mode<8&&!args.empty())return 2;
        if(!SetEvent(reinterpret_cast<HANDLE>(number(argv[6]))))return 2;
        if(mode==1)return 77;
        if(mode==2)return 0; // no response
        if(mode==3){Sleep(60000);return 0;}
        if(mode==4)TerminateProcess(GetCurrentProcess(),78);
        std::span<std::byte> response(static_cast<std::byte*>(out.p),output_size);
        std::copy_n(request.begin(),media::request_nonce_bytes,response.begin()+media::frame_header_bytes);
        if(mode==5)response[16]^=std::byte{1};
        media::wire_write(response,32,1);media::wire_write(response,36,1);
        if(mode==7){
            // This synthetic sentinel lives in the parent-owned workspace.
            // A low integrity process must not be able to overwrite it.
            const auto file=CreateFileW(L"sentinel.txt",GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
            if(file!=INVALID_HANDLE_VALUE){CloseHandle(file);return 79;}
            if(GetLastError()!=ERROR_ACCESS_DENIED)return 80;
        }
        if(mode==8||mode==10){
            if(args.empty()||args.size()%sizeof(wchar_t)||args.size()>8192)return 81;
            std::wstring path(args.size()/sizeof(wchar_t),L'\0');
            std::memcpy(path.data(),args.data(),args.size());
            // Request write authority without modifying a byte, even if the
            // security policy were incorrectly configured.
            const auto file=CreateFileW(path.c_str(),mode==8?GENERIC_READ:GENERIC_WRITE,
                FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
            if(file!=INVALID_HANDLE_VALUE){CloseHandle(file);return 82;}
            if(GetLastError()!=ERROR_ACCESS_DENIED)return 83;
        }
        if(mode==9){
            if(args.size()!=4)return 84;
            const auto port=media::wire_read(args,0);
            if(!port||port>65535)return 84;
            WSADATA data{};if(WSAStartup(MAKEWORD(2,2),&data)!=0)return 85;
            const auto sock=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
            // Return an explicit observation in the first RGB byte:
            // 1 = access denied, 2 = bounded silent drop, 3 = connected.
            // The parent, not the probe, decides whether isolation passed.
            if(sock==INVALID_SOCKET){
                const auto err=WSAGetLastError();WSACleanup();
                if(err!=WSAEACCES)return 86;
                response[40]=std::byte{1};
            }
            else{
                sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
                address.sin_port=htons(static_cast<u_short>(port));
                // WFP may drop AppContainer loopback traffic without an
                // immediate Winsock error. Report that separately.
                u_long nonblocking=1;
                if(ioctlsocket(sock,FIONBIO,&nonblocking)==SOCKET_ERROR){
                    closesocket(sock);WSACleanup();return 88;
                }
                const auto rc=connect(sock,reinterpret_cast<const sockaddr*>(&address),sizeof(address));
                int err=rc==SOCKET_ERROR?WSAGetLastError():0;
                if(err==WSAEWOULDBLOCK||err==WSAEINPROGRESS||err==WSAEALREADY){
                    fd_set writable,exceptional;
                    FD_ZERO(&writable);FD_ZERO(&exceptional);
                    FD_SET(sock,&writable);FD_SET(sock,&exceptional);
                    timeval deadline{3,0};
                    const auto ready=select(0,nullptr,&writable,&exceptional,&deadline);
                    if(ready==0){err=WSAETIMEDOUT;}
                    else{
                        if(ready==SOCKET_ERROR){closesocket(sock);WSACleanup();return 90;}
                        int length=sizeof(err);
                        if(getsockopt(sock,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&err),&length)==SOCKET_ERROR){
                            closesocket(sock);WSACleanup();return 91;
                        }
                    }
                }
                closesocket(sock);WSACleanup();
                if(err==WSAEACCES)response[40]=std::byte{1};
                else if(err==WSAETIMEDOUT)response[40]=std::byte{2};
                else if(err==0)response[40]=std::byte{3};
                else return 87;
            }
        }
        if(mode==11){
            if(!args.empty())return 92;
            wchar_t self[32768]{};
            const auto length=GetModuleFileNameW(nullptr,self,static_cast<DWORD>(std::size(self)));
            if(!length||length>=std::size(self))return 93;
            std::wstring command=L"\""+std::wstring(self,length)+L"\"";
            STARTUPINFOW startup{};startup.cb=sizeof(startup);
            PROCESS_INFORMATION child{};
            if(CreateProcessW(self,command.data(),nullptr,nullptr,FALSE,CREATE_SUSPENDED,
                nullptr,nullptr,&startup,&child)){
                TerminateProcess(child.hProcess,99);WaitForSingleObject(child.hProcess,5000);
                CloseHandle(child.hThread);CloseHandle(child.hProcess);
                return 94; // No code from the unexpected child was executed.
            }
            const auto error=GetLastError();
            if(error!=ERROR_ACCESS_DENIED&&error!=ERROR_NOT_ENOUGH_QUOTA)return 95;
        }
        if(mode==12){
            if(!args.empty())return 96;
            SetLastError(ERROR_SUCCESS);
            if(GetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",nullptr,0)!=0||
               GetLastError()!=ERROR_ENVVAR_NOT_FOUND)return 97;
        }
        media::seal_frame(response,media::rgb_frame_kind,27);
        if(mode==6)response[40]^=std::byte{1};
        return 0;
    }catch(...){return 3;}
}
