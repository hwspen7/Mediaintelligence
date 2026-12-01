#include "media/bmp_decode.hpp"
#include "media/binary_protocol.hpp"
#include <charconv>
#include <algorithm>
#include <stdexcept>
#include <string_view>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
namespace {
std::uintptr_t number(const char* arg){
    const std::string_view text(arg);
    std::uintptr_t value{};
    const auto r=std::from_chars(text.data(),text.data()+text.size(),value);
    if(r.ec!=std::errc{}||r.ptr!=text.data()+text.size()||!value)
        throw std::invalid_argument("Invalid IPC parameter");
    return value;
}
struct View{void* value{};~View(){if(value)UnmapViewOfFile(value);}};
}
namespace {
bool mitigations_active(){
    // Enable and verify before mapping any untrusted input. The native
    // loader and CRT startup are not covered by these runtime policies.
    PROCESS_MITIGATION_DYNAMIC_CODE_POLICY dynamic{};
    dynamic.ProhibitDynamicCode=1;
    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY extensions{};
    extensions.DisableExtensionPoints=1;
    PROCESS_MITIGATION_IMAGE_LOAD_POLICY images{};
    images.NoRemoteImages=1;images.NoLowMandatoryLabelImages=1;images.PreferSystem32Images=1;
    if(!SetProcessMitigationPolicy(ProcessDynamicCodePolicy,&dynamic,sizeof(dynamic))||
       !SetProcessMitigationPolicy(ProcessExtensionPointDisablePolicy,&extensions,sizeof(extensions))||
       !SetProcessMitigationPolicy(ProcessImageLoadPolicy,&images,sizeof(images)))return false;
    dynamic={};extensions={};images={};
    BOOL in_job{};
    const auto process=GetCurrentProcess();
    return IsProcessInJob(process,nullptr,&in_job)&&in_job&&
        GetProcessMitigationPolicy(process,ProcessDynamicCodePolicy,&dynamic,sizeof(dynamic))&&
        dynamic.ProhibitDynamicCode&&!dynamic.AllowThreadOptOut&&
        GetProcessMitigationPolicy(process,ProcessExtensionPointDisablePolicy,&extensions,sizeof(extensions))&&
        extensions.DisableExtensionPoints&&
        GetProcessMitigationPolicy(process,ProcessImageLoadPolicy,&images,sizeof(images))&&
        images.NoRemoteImages&&images.NoLowMandatoryLabelImages&&images.PreferSystem32Images;
}
}
int main(int argc,char** argv){
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    try{
        if(argc!=5||!mitigations_active()||!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))return 2;
        if(GetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",nullptr,0)!=0)return 2;
        const auto input=reinterpret_cast<HANDLE>(number(argv[1]));
        const auto input_size=number(argv[2]);
        const auto output=reinterpret_cast<HANDLE>(number(argv[3]));
        const auto output_size=number(argv[4]);
        if(input_size<=media::frame_header_bytes+media::request_nonce_bytes||
           input_size>media::bmp_ipc_limit+media::frame_header_bytes+media::request_nonce_bytes||output_size<=media::bmp_response_header||
           output_size>media::bmp_ipc_limit+media::bmp_response_header)return 2;
        View in{MapViewOfFile(input,FILE_MAP_READ,0,0,input_size)};
        View out{MapViewOfFile(output,FILE_MAP_WRITE,0,0,output_size)};
        if(!in.value||!out.value)return 2;
        const std::span<const std::byte> source(static_cast<const std::byte*>(in.value),input_size);
        const std::span<std::byte> target(static_cast<std::byte*>(out.value),output_size);
        const auto request=media::open_frame(source,media::bmp_request_kind);
        if(request.size()<=media::request_nonce_bytes)return 2;
        const auto decoded=media::decode_bmp_rgb(request.subspan(media::request_nonce_bytes),
            target.subspan(media::bmp_response_header));
        std::copy_n(request.begin(),media::request_nonce_bytes,target.begin()+media::frame_header_bytes);
        media::wire_write(target,32,decoded.width);media::wire_write(target,36,decoded.height);
        media::seal_frame(target,media::rgb_frame_kind,decoded.bytes+media::request_nonce_bytes+8);
        return 0;
    }catch(const std::exception&){return 3;}
}
