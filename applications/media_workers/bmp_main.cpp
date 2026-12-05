// Windows SDK configuration must precede all transitive Windows includes.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "image_processing/bmp_decode.hpp"
#ifdef MEDIA_VIDEO_WORKER
#include "video_decode.hpp"
#include "audio_decode.hpp"
#include "av_audit_decode.hpp"
#include "audio_processing/audio_intelligence.hpp"
#include "video_processing/video_intelligence.hpp"
#else
#include "image_decode.hpp"
#include "image_sequence_dispatch.hpp"
#include "professional_media/exr_blocks.hpp"
#include "professional_media/raw_mosaic.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "raw_native_decode.hpp"
#include "raw_mosaic_decode.hpp"
#include "exr_native_decode.hpp"
#endif
#endif
#include "execution_runtime/binary_protocol.hpp"
#include <charconv>
#include <algorithm>
#include <stdexcept>
#include <string_view>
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
bool restricted_identity(){
    HANDLE token{};
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return false;
    struct Guard {HANDLE value;~Guard(){CloseHandle(value);}} guard{token};
    DWORD size{};
    GetTokenInformation(token,TokenIntegrityLevel,nullptr,0,&size);
    if(!size||size>4096)return false;
    std::vector<std::byte> storage(size);
    if(!GetTokenInformation(token,TokenIntegrityLevel,storage.data(),size,&size))return false;
    const auto sid=reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(storage.data())->Label.Sid;
    if(!IsValidSid(sid)||!*GetSidSubAuthorityCount(sid))return false;
    const auto rid=*GetSidSubAuthority(sid,static_cast<DWORD>(*GetSidSubAuthorityCount(sid)-1));
    if(rid>SECURITY_MANDATORY_LOW_RID)return false;
    DWORD container{};
    if(!GetTokenInformation(token,TokenIsAppContainer,&container,sizeof(container),&size))return false;
    if(container){
        size=0;GetTokenInformation(token,TokenCapabilities,nullptr,0,&size);
        if(!size||size>65536)return false;
        storage.resize(size);
        if(!GetTokenInformation(token,TokenCapabilities,storage.data(),size,&size))return false;
        return reinterpret_cast<const TOKEN_GROUPS*>(storage.data())->GroupCount==0;
    }
    // IsTokenRestricted tests the restricting-SID list, not removed
    // privileges. Validate the actual privilege reduction instead.
    size=0;GetTokenInformation(token,TokenPrivileges,nullptr,0,&size);
    if(!size||size>65536)return false;
    storage.resize(size);
    if(!GetTokenInformation(token,TokenPrivileges,storage.data(),size,&size))return false;
    const auto* privileges=reinterpret_cast<const TOKEN_PRIVILEGES*>(storage.data());
    LUID traverse{};
    if(!LookupPrivilegeValueW(nullptr,L"SeChangeNotifyPrivilege",&traverse))return false;
    for(DWORD i=0;i<privileges->PrivilegeCount;++i){
        const auto& privilege=privileges->Privileges[i];
        if(privilege.Luid.LowPart!=traverse.LowPart||privilege.Luid.HighPart!=traverse.HighPart)return false;
    }
    return true;
}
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
#ifdef MEDIA_VIDEO_WORKER
        if(argc!=7&&argc!=9)return 2;
#else
        if(argc!=7&&argc!=9)return 2;
#endif
        if(!SetEvent(reinterpret_cast<HANDLE>(number(argv[5]))))return 2;
        if(!restricted_identity()||!mitigations_active()||!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))return 2;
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
        #ifdef MEDIA_VIDEO_WORKER
        const auto request=media::open_frame(source,media::video_request_kind);
#else
        const auto request_type=media::wire_read(source,4);
        const bool image_sequence=request_type==media::sequence::request_kind||request_type==media::sequence::managed_request_kind;
        const bool typed_tiff=request_type==media::native_tiff::request_kind;
        const bool color_managed=request_type==media::color_managed_request_kind;
        const bool raw_image=request_type==media::raw_image_request_kind;
        const bool native_exr=request_type==media::native_exr::request_kind;
        const bool native_raw=request_type==media::native_raw::request_kind;
        const bool streaming=image_sequence||typed_tiff||native_exr||native_raw;
        if((streaming&&argc!=9)||(!streaming&&argc!=7))return 2;
        const auto request=media::open_frame(source,(streaming||color_managed||raw_image)?request_type:media::bmp_request_kind);
#endif
        if(request.size()<=media::request_nonce_bytes)return 2;
        if(!SetEvent(reinterpret_cast<HANDLE>(number(argv[6]))))return 2;
#ifdef MEDIA_VIDEO_WORKER
        try{
        std::function<void(std::size_t)> publish;
        if(argc==9){
            const auto page=reinterpret_cast<HANDLE>(number(argv[7]));
            const auto ack=reinterpret_cast<HANDLE>(number(argv[8]));
            publish=[&,page,ack](std::size_t size){
                std::copy_n(request.begin(),media::request_nonce_bytes,target.begin()+media::frame_header_bytes);
                media::seal_frame(target,media::video_response_kind,size+media::request_nonce_bytes);
                if(!SetEvent(page)||WaitForSingleObject(ack,600000)!=WAIT_OBJECT_0)
                    throw std::runtime_error("Continuous video page acknowledgement failed");
            };
        }
        const auto payload=request.subspan(media::request_nonce_bytes);
        const auto response_payload=target.subspan(media::frame_header_bytes+media::request_nonce_bytes);
        const bool audio=payload.size()==media::video_request_bytes&&media::wire_read(payload,32)==media::audio_request_mode;
        const bool audit=payload.size()==media::video_request_bytes&&media::wire_read(payload,32)==media::av_audit_mode;
        if((audio||audit)&&publish)throw std::invalid_argument("Unexpected page events");
        const auto bytes=audit?decode_av_audit(payload,response_payload):audio?decode_audio_samples(payload,response_payload):decode_video_samples(payload,response_payload,publish);
        std::copy_n(request.begin(),media::request_nonce_bytes,target.begin()+media::frame_header_bytes);
        media::seal_frame(target,media::video_response_kind,bytes+media::request_nonce_bytes);
        }catch(const std::exception& error){
            const std::string_view message(error.what());
            const auto count=std::min<std::size_t>({message.size(),256,target.size()-media::frame_header_bytes-media::request_nonce_bytes});
            std::copy_n(request.begin(),media::request_nonce_bytes,target.begin()+media::frame_header_bytes);
            for(std::size_t i=0;i<count;++i)target[media::frame_header_bytes+media::request_nonce_bytes+i]=
                static_cast<std::byte>(static_cast<unsigned char>(message[i]));
            media::seal_frame(target,media::worker_error_kind,media::request_nonce_bytes+count);
            return 3;
        }
#else
        try{
        if(streaming){
            const auto response_type=native_raw?media::native_raw::response_kind:
                native_exr?media::native_exr::response_kind:
                typed_tiff?media::native_tiff::response_kind:media::sequence::response_kind;
            const auto page=reinterpret_cast<HANDLE>(number(argv[7]));
            const auto ack=reinterpret_cast<HANDLE>(number(argv[8]));
            const auto publish=[&](std::size_t size){
                std::copy_n(request.begin(),media::request_nonce_bytes,target.begin()+media::frame_header_bytes);
                media::seal_frame(target,response_type,size+media::request_nonce_bytes);
                if(!SetEvent(page)||WaitForSingleObject(ack,600000)!=WAIT_OBJECT_0)
                    throw std::runtime_error("Sequence page acknowledgement failed");
            };
            const auto payload=request.subspan(media::request_nonce_bytes);
            const auto output_payload=target.subspan(media::frame_header_bytes+media::request_nonce_bytes);
            std::size_t bytes{};
            if(native_raw){
#ifdef MEDIA_PROFESSIONAL_CODECS
                bytes=media_worker::raw_mosaic::decode(payload,output_payload,publish);
#else
                throw std::runtime_error("Professional RAW mosaic SDK not built");
#endif
            }else if(native_exr){
#ifdef MEDIA_PROFESSIONAL_CODECS
                bytes=media_worker::exr::request(payload,output_payload,publish);
#else
                throw std::runtime_error("Professional EXR SDK not built");
#endif
            }else bytes=typed_tiff?media_worker::decode_native_tiff_request(payload,output_payload,publish):
                media_worker::decode_sequence_request(payload,output_payload,publish,request_type==media::sequence::managed_request_kind);
            std::copy_n(request.begin(),media::request_nonce_bytes,target.begin()+media::frame_header_bytes);
            media::seal_frame(target,response_type,bytes+media::request_nonce_bytes);
            return 0;
        }
        media::DecodedDimensions decoded;
        if(raw_image){
#ifdef MEDIA_PROFESSIONAL_CODECS
            DWORD appcontainer{},token_size{};HANDLE token{};
            if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))
                throw std::runtime_error("RAW requires AppContainer");
            const auto valid=GetTokenInformation(token,TokenIsAppContainer,&appcontainer,sizeof(appcontainer),&token_size);
            CloseHandle(token);
            if(!valid||!appcontainer)throw std::runtime_error("RAW requires AppContainer");
            decoded=media_worker::decode_raw_rgb(request.subspan(media::request_nonce_bytes),
                target.subspan(media::bmp_response_header));
#else
            throw std::runtime_error("Professional RAW SDK not built");
#endif
        }else decoded=decode_image_rgb(request.subspan(media::request_nonce_bytes),
            target.subspan(media::bmp_response_header),color_managed);
        std::copy_n(request.begin(),media::request_nonce_bytes,target.begin()+media::frame_header_bytes);
        media::wire_write(target,32,decoded.width);media::wire_write(target,36,decoded.height);
        media::seal_frame(target,media::rgb_frame_kind,decoded.bytes+media::request_nonce_bytes+8);
        }catch(const std::exception& error){
            const std::string_view message(error.what());
            const auto count=std::min<std::size_t>({message.size(),256,target.size()-media::frame_header_bytes-media::request_nonce_bytes});
            std::copy_n(request.begin(),media::request_nonce_bytes,target.begin()+media::frame_header_bytes);
            for(std::size_t i=0;i<count;++i)target[media::frame_header_bytes+media::request_nonce_bytes+i]=
                static_cast<std::byte>(static_cast<unsigned char>(message[i]));
            media::seal_frame(target,media::worker_error_kind,media::request_nonce_bytes+count);
            return 3;
        }
#endif
        return 0;
    }catch(const std::exception&){return 3;}
}
