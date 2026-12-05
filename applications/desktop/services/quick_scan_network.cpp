#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "quick_scan_network.hpp"
#include <cstdio>
#include <cstring>

namespace quick_scan_network {
namespace {
struct Winsock{
    int status{};
    Winsock(){WSADATA info{};status=WSAStartup(MAKEWORD(2,2),&info);}
    ~Winsock(){if(!status)WSACleanup();}
};
struct Socket{
    SOCKET value=INVALID_SOCKET;
    explicit Socket(SOCKET s):value(s){}
    ~Socket(){if(value!=INVALID_SOCKET)closesocket(value);}
    Socket(const Socket&)=delete;
    Socket& operator=(const Socket&)=delete;
};
bool fail(const char* stage,int code){
    std::fprintf(stderr,"Quick Scan: loopback control %s; code=%d\n",stage,code);
    std::fflush(stderr);return false;
}
struct Endpoint{
    sockaddr_storage address{};
    int length{};
    explicit Endpoint(int family,std::uint16_t port=0){
        if(family==AF_INET){
            sockaddr_in ipv4{};ipv4.sin_family=AF_INET;ipv4.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            ipv4.sin_port=htons(port);length=static_cast<int>(sizeof(ipv4));
            std::memcpy(&address,&ipv4,sizeof(ipv4));
        }else{
            sockaddr_in6 ipv6{};ipv6.sin6_family=AF_INET6;ipv6.sin6_addr.u.Byte[15]=1;
            ipv6.sin6_port=htons(port);length=static_cast<int>(sizeof(ipv6));
            std::memcpy(&address,&ipv6,sizeof(ipv6));
        }
    }
    sockaddr* native(){return reinterpret_cast<sockaddr*>(&address);}
    std::uint16_t port()const{
        if(address.ss_family==AF_INET){
            sockaddr_in addr{};std::memcpy(&addr,&address,sizeof(addr));return ntohs(addr.sin_port);
        }
        sockaddr_in6 addr{};std::memcpy(&addr,&address,sizeof(addr));return ntohs(addr.sin6_port);
    }
};
bool listen_local(SOCKET socket_handle,Endpoint& endpoint){
    if(socket_handle==INVALID_SOCKET)return fail("socket",WSAGetLastError());
    const BOOL exclusive=TRUE;
    if(setsockopt(socket_handle,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),static_cast<int>(sizeof(exclusive)))||
        bind(socket_handle,endpoint.native(),endpoint.length)||listen(socket_handle,4)||
        getsockname(socket_handle,endpoint.native(),&endpoint.length))
        return fail("bind/listen",WSAGetLastError());
    u_long nonblocking=1;
    if(ioctlsocket(socket_handle,FIONBIO,&nonblocking))return fail("nonblocking listener",WSAGetLastError());
    return endpoint.port()!=0;
}
bool positive(SOCKET listener,Endpoint& endpoint){
    Socket client(socket(endpoint.address.ss_family,SOCK_STREAM,IPPROTO_TCP));
    if(client.value==INVALID_SOCKET)return fail("positive socket",WSAGetLastError());
    u_long nonblocking=1;
    if(ioctlsocket(client.value,FIONBIO,&nonblocking))return fail("positive nonblocking",WSAGetLastError());
    if(connect(client.value,endpoint.native(),endpoint.length)==SOCKET_ERROR){
        const auto error=WSAGetLastError();
        if(error!=WSAEWOULDBLOCK)return fail("positive connect",error);
        fd_set ready{},failed{};FD_SET(client.value,&ready);FD_SET(client.value,&failed);
        timeval wait{1,0};
        if(select(0,nullptr,&ready,&failed,&wait)<=0||!FD_ISSET(client.value,&ready))
            return fail("positive connection not established",WSAGetLastError());
        int status{},size=static_cast<int>(sizeof(status));
        if(getsockopt(client.value,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&status),&size)||status)
            return fail("positive connection status",status);
    }
    fd_set incoming{};FD_SET(listener,&incoming);timeval wait{1,0};
    if(select(0,&incoming,nullptr,nullptr,&wait)!=1)return fail("positive accept timeout",WSAETIMEDOUT);
    Socket peer(accept(listener,nullptr,nullptr));
    if(peer.value==INVALID_SOCKET)return fail("positive accept",WSAGetLastError());
    return true;
}
bool no_connection(SOCKET listener){
    fd_set incoming{};FD_SET(listener,&incoming);timeval wait{0,0};
    const auto result=select(0,&incoming,nullptr,nullptr,&wait);
    return result==0||fail("unexpected connection or listener error",result==SOCKET_ERROR?WSAGetLastError():WSAEACCES);
}
}
bool verify_loopback(const Probe& probe){
    Winsock runtime;
    if(runtime.status)return fail("WSAStartup",runtime.status);
    Socket ipv4(socket(AF_INET,SOCK_STREAM,IPPROTO_TCP)),ipv6(socket(AF_INET6,SOCK_STREAM,IPPROTO_TCP));
    Endpoint v4(AF_INET),v6(AF_INET6);
    if(!listen_local(ipv4.value,v4)||!listen_local(ipv6.value,v6))return false;
    if(!positive(ipv4.value,v4)||!positive(ipv6.value,v6)||
        !no_connection(ipv4.value)||!no_connection(ipv6.value))return false;
    if(!probe({v4.port(),v6.port()}))return false;
    if(!no_connection(ipv4.value)||!no_connection(ipv6.value))return false;
    return positive(ipv4.value,v4)&&positive(ipv6.value,v6)&&
        no_connection(ipv4.value)&&no_connection(ipv6.value);
}
}
