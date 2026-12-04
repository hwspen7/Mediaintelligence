#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <array>
#include <cstddef>
#include <string_view>
#include "storage_engine/quick_scan_protocol.hpp"
#include "storage_engine/media_formats.hpp"

namespace {
using namespace media::quick_scan_wire;
bool transfer(HANDLE pipe,void* data,DWORD bytes,bool writing){
    auto* cursor=static_cast<char*>(data);
    while(bytes){
        DWORD done{};
        const BOOL ok=writing?WriteFile(pipe,cursor,bytes,&done,nullptr):ReadFile(pipe,cursor,bytes,&done,nullptr);
        if(!ok||!done||done>bytes)return false;
        cursor+=done;bytes-=done;
    }
    return true;
}
bool isolated(){
    HANDLE token{};
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return false;
    DWORD flag{},size{};
    const bool container=GetTokenInformation(token,TokenIsAppContainer,&flag,sizeof(flag),&size)&&flag;
    GetTokenInformation(token,TokenCapabilities,nullptr,0,&size);
    alignas(TOKEN_GROUPS) std::array<std::byte,4096> data{};
    const bool empty=size<=data.size()&&size&&GetTokenInformation(token,TokenCapabilities,data.data(),size,&size)&&
        reinterpret_cast<const TOKEN_GROUPS*>(data.data())->GroupCount==0;
    CloseHandle(token);
    BOOL job=FALSE;
    return container&&empty&&IsProcessInJob(GetCurrentProcess(),nullptr,&job)&&job;
}
bool network_probe(){
    // A capability-less AppContainer must not connect even to a local
    // endpoint. No external address, DNS lookup or application data is used.
    WSADATA data{};
    if(WSAStartup(MAKEWORD(2,2),&data)!=0)return false;
    bool denied=true;
    for(const int family:{AF_INET,AF_INET6}){
        const SOCKET socket_handle=socket(family,SOCK_STREAM,IPPROTO_TCP);
        if(socket_handle==INVALID_SOCKET){
            const auto error=WSAGetLastError();
            if(error!=WSAEACCES&&error!=WSAEAFNOSUPPORT&&error!=WSAEPROTONOSUPPORT)denied=false;
            continue;
        }
        int result{};
        if(family==AF_INET){
            sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(9);
            address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            result=connect(socket_handle,reinterpret_cast<const sockaddr*>(&address),static_cast<int>(sizeof(address)));
        }else{
            sockaddr_in6 address{};address.sin6_family=AF_INET6;address.sin6_port=htons(9);address.sin6_addr.u.Byte[15]=1;
            result=connect(socket_handle,reinterpret_cast<const sockaddr*>(&address),static_cast<int>(sizeof(address)));
        }
        const auto error=WSAGetLastError();closesocket(socket_handle);
        if(result!=SOCKET_ERROR||error!=WSAEACCES)denied=false;
    }
    WSACleanup();return denied;
}
}
int main(){
    if(!isolated())return 4;
    const HANDLE input=GetStdHandle(STD_INPUT_HANDLE),output=GetStdHandle(STD_OUTPUT_HANDLE);
    if(GetFileType(input)!=FILE_TYPE_PIPE||GetFileType(output)!=FILE_TYPE_PIPE)return 4;
    for(;;){
        Request request{};
        if(!transfer(input,&request,static_cast<DWORD>(sizeof(request)),false))return 2;
        if(request.signature!=magic||request.count>batch_limit+1)return 2;
        Response response{};response.signature=magic;response.count=request.count;
        if(request.count==batch_limit+1){
            response.family[0]=network_probe()?1u:0u;
            if(!transfer(output,&response,static_cast<DWORD>(sizeof(response)),true))return 3;
            continue;
        }
        if(!request.count){
            // Zero records is an explicit termination, not an incomplete read.
            return transfer(output,&response,static_cast<DWORD>(sizeof(response)),true)?0:3;
        }
        for(std::uint32_t i=0;i<request.count;++i){
            const auto& extension=request.extensions[i];
            std::size_t length=0;
            while(length<extension.size()&&extension[length])++length;
            if(!length||length==extension.size()||extension[0]!='.')continue;
            bool valid=true;
            for(std::size_t j=1;j<length;++j){
                const auto c=extension[j];
                if(!((c>='a'&&c<='z')||(c>='0'&&c<='9'))){valid=false;break;}
            }
            if(!valid)continue;
            const auto* format=media::find_format(std::u8string_view(
                reinterpret_cast<const char8_t*>(extension.data()),length));
            if(format)response.family[i]=format->family==media::FormatFamily::image?1u:
                format->family==media::FormatFamily::video?2u:3u;
        }
        if(!transfer(output,&response,static_cast<DWORD>(sizeof(response)),true))return 3;
    }
}
