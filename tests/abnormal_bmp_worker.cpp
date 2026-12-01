// Test-only worker. Never included in a release build.
#include "media/binary_protocol.hpp"
#include <algorithm>
#include <charconv>
#include <string_view>
#include <string>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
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
        if(request.size()<media::request_nonce_bytes+1)return 2;
        const auto payload=request.subspan(media::request_nonce_bytes);
        const auto mode=std::to_integer<unsigned>(payload[0]);
        if(mode!=8&&payload.size()!=1)return 2;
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
        if(mode==8){
            // The parent owns a known existing private file and a live
            // loopback listener. Require explicit denial, never file-not-found
            // or an unreachable endpoint as a substitute for isolation.
            if(payload.size()<=3||(payload.size()-3)%sizeof(wchar_t)!=0)return 81;
            const auto port=std::to_integer<unsigned>(payload[1])|
                (std::to_integer<unsigned>(payload[2])<<8);
            if(!port)return 81;
            std::wstring path((payload.size()-3)/sizeof(wchar_t),L'\0');
            std::memcpy(path.data(),payload.data()+3,payload.size()-3);
            if(path.find(L'\0')!=std::wstring::npos)return 81;
            const auto file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
                OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(file!=INVALID_HANDLE_VALUE){CloseHandle(file);return 82;}
            if(GetLastError()!=ERROR_ACCESS_DENIED)return 83;
            WSADATA data{};
            if(WSAStartup(MAKEWORD(2,2),&data)!=0)return 84;
            const auto sock=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
            if(sock==INVALID_SOCKET){WSACleanup();return 85;}
            sockaddr_in endpoint{};
            endpoint.sin_family=AF_INET;
            endpoint.sin_port=htons(static_cast<u_short>(port));
            endpoint.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            const auto connected=connect(sock,reinterpret_cast<const sockaddr*>(&endpoint),sizeof(endpoint));
            const auto error=WSAGetLastError();
            closesocket(sock);WSACleanup();
            if(connected!=SOCKET_ERROR||error!=WSAEACCES)return 86;
        }
        media::seal_frame(response,media::rgb_frame_kind,27);
        if(mode==6)response[40]^=std::byte{1};
        return 0;
    }catch(...){return 3;}
}
