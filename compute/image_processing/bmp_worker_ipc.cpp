#include "image_processing/bmp_decode.hpp"
#include "image_processing/image_sequence_ipc.hpp"
#include "image_processing/native_tiff_ipc.hpp"
#include "professional_media/exr_blocks.hpp"
#include "professional_media/raw_mosaic.hpp"
#include "video_processing/video_intelligence.hpp"
#include "video_processing/video_sampling_clock.hpp"
#include "audio_processing/audio_intelligence.hpp"
#include "professional_media/av_audit.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include "system_security/private_workspace.hpp"
#include "system_security/path_policy.hpp"
#include <algorithm>
#include <iterator>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <string_view>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <userenv.h>
#include <objbase.h>
#endif
namespace media {
#ifdef _WIN32
namespace {
struct Handle{HANDLE value{};~Handle(){if(value&&value!=INVALID_HANDLE_VALUE)CloseHandle(value);}};
struct View{void* value{};~View(){if(value)UnmapViewOfFile(value);}};
struct Attributes{
    std::vector<std::byte> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST value{};
    ~Attributes(){if(value)DeleteProcThreadAttributeList(value);}
};
[[noreturn]] void fail(const char* message,DWORD code=GetLastError()){
    throw std::system_error(static_cast<int>(code),std::system_category(),message);
}
// A restricted primary token with low mandatory integrity. This removes
// privileges and blocks writes to ordinary medium-integrity objects. It is
// not AppContainer and does not revoke all read or network authority.
void make_decoder_token(Handle& restricted){
    Handle original;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY|TOKEN_DUPLICATE|TOKEN_ASSIGN_PRIMARY|TOKEN_ADJUST_DEFAULT,&original.value))
        fail("Open decoder source token");
    if(!CreateRestrictedToken(original.value,DISABLE_MAX_PRIVILEGE|LUA_TOKEN,0,nullptr,0,nullptr,0,nullptr,&restricted.value))
        fail("Create restricted decoder token");
    PSID sid{};
    if(!ConvertStringSidToSidW(L"S-1-16-4096",&sid))fail("Create low integrity SID");
    struct Local {PSID value;~Local(){if(value)LocalFree(value);}} label_sid{sid};
    TOKEN_MANDATORY_LABEL label{};
    label.Label.Sid=sid;label.Label.Attributes=SE_GROUP_INTEGRITY;
    if(!SetTokenInformation(restricted.value,TokenIntegrityLevel,&label,
        static_cast<DWORD>(sizeof(label)+GetLengthSid(sid))))fail("Set decoder integrity");
}
// Only journal names minted by this decoder, inside an ACL-verified workspace.
// An exclusive handle is held by the controller throughout the profile lifetime.
constexpr std::wstring_view profile_prefix=L"MediaIntelligence.Decoder.";
constexpr std::wstring_view marker_suffix=L".profile-lease";
bool valid_profile_name(std::wstring_view name){
    if(!name.starts_with(profile_prefix)||name.size()!=profile_prefix.size()+2*request_nonce_bytes)return false;
    for(const auto c:name.substr(profile_prefix.size()))if(!((c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f')))return false;
    return true;
}
bool profile_removed(HRESULT hr){
    return SUCCEEDED(hr)||hr==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)||
        hr==HRESULT_FROM_WIN32(ERROR_NOT_FOUND)||hr==HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}
void erase_lease(HANDLE file){
    FILE_DISPOSITION_INFO disposition{TRUE};
    if(!SetFileInformationByHandle(file,FileDispositionInfo,&disposition,sizeof(disposition)))
        fail("Remove decoder profile lease");
}
void recover_profiles(const std::filesystem::path& work){
    // Bound work on every admission. Do not follow symlinks or remove other
    // applications' profiles. Sharing violation means another controller owns it.
    unsigned checked{};
    for(const auto& entry:std::filesystem::directory_iterator(std::filesystem::path(win32_file_path(work)))){
        const auto filename=entry.path().filename().native();
        if(!filename.ends_with(marker_suffix))continue;
        const auto name=filename.substr(0,filename.size()-marker_suffix.size());
        if(!valid_profile_name(name))continue;
        if(++checked>256)throw std::runtime_error("Decoder profile recovery budget exhausted");
        Handle lease{CreateFileW(win32_file_path(work/entry.path().filename()).c_str(),GENERIC_READ|DELETE,0,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
        if(lease.value==INVALID_HANDLE_VALUE){
            const auto error=GetLastError();
            if(error==ERROR_SHARING_VIOLATION||error==ERROR_FILE_NOT_FOUND)continue;
            fail("Open decoder profile recovery lease",error);
        }
        FILE_ATTRIBUTE_TAG_INFO tag{};
        LARGE_INTEGER size{};
        if(!GetFileInformationByHandleEx(lease.value,FileAttributeTagInfo,&tag,sizeof(tag))||
           !GetFileSizeEx(lease.value,&size)||size.QuadPart!=0||
           (tag.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)))
            throw std::runtime_error("Invalid decoder recovery lease");
        // The job is terminated by the kernel after controller death. Profile
        // deletion may transiently fail while that termination is completing.
        if(profile_removed(DeleteAppContainerProfile(name.c_str())))erase_lease(lease.value);
    }
}
// Unique, no-capability profile. Stage a verified copy inside the profile
// instead of granting the sandbox access to the original installation tree.
struct ContainerProfile {
    std::wstring name;
    PSID sid{};
    std::filesystem::path directory;
    Handle lease;
    ~ContainerProfile(){
        if(sid){
            if(profile_removed(DeleteAppContainerProfile(name.c_str()))){
                try{erase_lease(lease.value);}catch(...){}
            }
            FreeSid(sid);
        }
    }
    void create(std::span<const std::byte> nonce,const std::filesystem::path& workspace){
        name=profile_prefix;
        constexpr wchar_t digits[]=L"0123456789abcdef";
        for(auto byte:nonce){
            const auto n=std::to_integer<unsigned>(byte);
            name.push_back(digits[n>>4]);name.push_back(digits[n&15]);
        }
        const auto path_name=workspace/(name+std::wstring(marker_suffix));
        lease.value=CreateFileW(win32_file_path(path_name).c_str(),GENERIC_READ|GENERIC_WRITE|DELETE,0,nullptr,
            CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(lease.value==INVALID_HANDLE_VALUE)fail("Create decoder recovery lease");
        if(!FlushFileBuffers(lease.value))fail("Flush decoder recovery lease");
        const auto create_status=CreateAppContainerProfile(name.c_str(),name.c_str(),L"Isolated media decoder",nullptr,0,&sid);
        if(FAILED(create_status)){
            // Do not remove an existing profile if profile creation collided.
            if(create_status==HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))erase_lease(lease.value);
            throw std::runtime_error("Create isolated decoder profile failed");
        }
        LPWSTR sid_text{};
        if(!ConvertSidToStringSidW(sid,&sid_text))fail("Convert decoder profile SID");
        struct Local{LPWSTR value;~Local(){LocalFree(value);}} text{sid_text};
        LPWSTR path{};
        const auto hr=GetAppContainerFolderPath(sid_text,&path);
        struct TaskMemory{LPWSTR value;~TaskMemory(){CoTaskMemFree(value);}} memory{path};
        if(FAILED(hr)||!path)throw std::runtime_error("Locate isolated decoder profile failed");
        directory=std::filesystem::path(path);
    }
    void cleanup(){
        if(!sid)return;
        const auto hr=DeleteAppContainerProfile(name.c_str());
        if(!profile_removed(hr))throw std::runtime_error("Remove isolated decoder profile failed");
        FreeSid(sid);sid=nullptr;
        erase_lease(lease.value);
    }
};
void verify_container_process(HANDLE process,PSID expected_sid){
    Handle token;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token.value))fail("Open isolated decoder token");
    DWORD is_container{},length{};
    if(!GetTokenInformation(token.value,TokenIsAppContainer,&is_container,sizeof(is_container),&length)||!is_container)
        throw std::runtime_error("Decoder process is not an AppContainer");
    GetTokenInformation(token.value,TokenAppContainerSid,nullptr,0,&length);
    if(!length||length>4096)throw std::runtime_error("Invalid decoder container SID extent");
    std::vector<std::byte> storage(length);
    if(!GetTokenInformation(token.value,TokenAppContainerSid,storage.data(),length,&length))
        fail("Read isolated decoder SID");
    const auto* info=reinterpret_cast<const TOKEN_APPCONTAINER_INFORMATION*>(storage.data());
    if(!info->TokenAppContainer||!EqualSid(info->TokenAppContainer,expected_sid))
        throw std::runtime_error("Decoder AppContainer identity mismatch");
    length=0;GetTokenInformation(token.value,TokenCapabilities,nullptr,0,&length);
    if(!length||length>65536)throw std::runtime_error("Invalid capability extent");
    storage.resize(length);
    if(!GetTokenInformation(token.value,TokenCapabilities,storage.data(),length,&length))
        fail("Read isolated decoder capabilities");
    if(reinterpret_cast<const TOKEN_GROUPS*>(storage.data())->GroupCount!=0)
        throw std::runtime_error("Unexpected decoder capabilities");
}
std::wstring clean_environment(const std::filesystem::path& work,bool isolated){
    wchar_t windows[MAX_PATH+1]{};
    const auto n=GetWindowsDirectoryW(windows,static_cast<UINT>(std::size(windows)));
    if(!n||n>=std::size(windows))fail("Read Windows directory");
    // Sorted explicit Unicode environment. No inherited PATH, credentials,
    // application configuration, user profile or proxy variables.
    std::wstring result;
    // AppContainer creation requires LOCALAPPDATA in the explicit environment.
    // Use only the isolated profile, never inherit the caller\'s private environment.
    if(isolated){result=L"LOCALAPPDATA="+work.native();result.push_back(L'\0');}
    result+=L"PATH="+std::wstring(windows,n)+L"\\System32";
    result.push_back(L'\0');result+=L"SystemRoot="+std::wstring(windows,n);
    result.push_back(L'\0');result+=L"TEMP="+work.native();
    result.push_back(L'\0');result+=L"TMP="+work.native();
    result.push_back(L'\0');result+=L"WINDIR="+std::wstring(windows,n);
    result.push_back(L'\0');result.push_back(L'\0');
    return result;
}
}
#endif
namespace {
std::vector<std::byte> exchange_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    std::span<const std::byte> input,std::size_t output_limit,WorkerLimits limits,std::stop_token stop,
    std::uint32_t request_kind,std::uint32_t response_kind,std::uintptr_t source_handle=0,
    const std::function<void(std::span<const std::byte>)>& on_page={}){
    if(input.empty()||input.size()>bmp_ipc_limit||!output_limit||output_limit>bmp_ipc_limit||
       limits.memory_bytes<64*1024*1024||!limits.timeout_ms||limits.timeout_ms>600000)
        throw std::invalid_argument("Invalid decoder worker limits");
    if(stop.stop_requested())throw Cancelled{};
#ifdef _WIN32
    static std::mutex gate;
    std::unique_lock lock(gate,std::try_to_lock);
    if(!lock.owns_lock())throw std::runtime_error("Decoder worker admission exhausted");
    const auto exe=checked_absolute_path(executable),work=checked_absolute_path(workspace);
    verify_private_workspace(work);
    FileReader held(exe);
    const auto verified=verify_artifact(exe,expected,stop);
    if(held.identity()!=verified.identity)throw std::runtime_error("Worker identity changed");
    const auto response_size=output_limit+bmp_response_header;
    const auto request_size=frame_header_bytes+request_nonce_bytes+input.size();
    std::array<std::byte,request_nonce_bytes> nonce{};
    if(BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(nonce.data()),static_cast<ULONG>(nonce.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
        throw std::runtime_error("Generate decoder request nonce failed");
    ContainerProfile profile;
    std::unique_ptr<FileReader> staged_reader;
    auto launch_exe=exe,launch_work=work;
    const bool isolated=limits.isolation==WorkerIsolation::app_container;
    if(!isolated&&limits.isolation!=WorkerIsolation::restricted_token)throw std::invalid_argument("Unknown isolation policy");
    if(isolated){
        recover_profiles(work);
        profile.create(nonce,work);
        launch_work=profile.directory;
        launch_exe=launch_work/L"media-decoder.exe";
        if(!CopyFileW(win32_file_path(exe).c_str(),win32_file_path(launch_exe).c_str(),TRUE))fail("Stage isolated decoder");
        staged_reader=std::make_unique<FileReader>(launch_exe);
        const auto stage=verify_artifact(launch_exe,expected,stop);
        if(staged_reader->identity()!=stage.identity)throw std::runtime_error("Staged decoder changed");
    }
    Handle source{CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,
        static_cast<DWORD>(request_size),nullptr)};
    Handle target{CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,
        static_cast<DWORD>(response_size),nullptr)};
    if(!source.value||!target.value)fail("Create bounded decoder mappings");
    View in{MapViewOfFile(source.value,FILE_MAP_WRITE,0,0,request_size)};
    View out{MapViewOfFile(target.value,FILE_MAP_READ,0,0,response_size)};
    if(!in.value||!out.value)fail("Map decoder buffers");
    std::span<std::byte> request(static_cast<std::byte*>(in.value),request_size);
    std::copy(nonce.begin(),nonce.end(),request.begin()+frame_header_bytes);
    std::copy(input.begin(),input.end(),request.begin()+frame_header_bytes+request_nonce_bytes);
    seal_frame(request,request_kind,request_nonce_bytes+input.size());
    Handle child_input,child_output;
    if(!DuplicateHandle(GetCurrentProcess(),source.value,GetCurrentProcess(),&child_input.value,
        FILE_MAP_READ,TRUE,0)||!DuplicateHandle(GetCurrentProcess(),target.value,GetCurrentProcess(),
        &child_output.value,FILE_MAP_WRITE,TRUE,0))fail("Create restricted mapping handles");
    Handle entered{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    Handle ready{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    Handle child_entered,child_ready;
    if(!entered.value||!ready.value||
       !DuplicateHandle(GetCurrentProcess(),entered.value,GetCurrentProcess(),&child_entered.value,
            EVENT_MODIFY_STATE,TRUE,0)||
       !DuplicateHandle(GetCurrentProcess(),ready.value,GetCurrentProcess(),&child_ready.value,
            EVENT_MODIFY_STATE,TRUE,0))fail("Create decoder startup diagnostic events");
    std::vector<HANDLE> handles{child_input.value,child_output.value,child_entered.value,child_ready.value};
    if(source_handle)handles.push_back(reinterpret_cast<HANDLE>(source_handle));
    Handle page_ready,ack,child_page_ready,child_ack;
    if(on_page){
        const bool video=source_handle&&response_kind==video_response_kind;
        const bool image=!source_handle&&(request_kind==sequence::request_kind||request_kind==sequence::managed_request_kind)&&response_kind==sequence::response_kind;
        const bool typed=source_handle&&request_kind==native_tiff::request_kind&&response_kind==native_tiff::response_kind;
        const bool exr=source_handle&&request_kind==native_exr::request_kind&&response_kind==native_exr::response_kind;
        const bool raw=source_handle&&request_kind==native_raw::request_kind&&response_kind==native_raw::response_kind;
        if(!video&&!image&&!typed&&!exr&&!raw)throw std::invalid_argument("Invalid streaming worker request");
        page_ready.value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        ack.value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!page_ready.value||!ack.value||
           !DuplicateHandle(GetCurrentProcess(),page_ready.value,GetCurrentProcess(),&child_page_ready.value,EVENT_MODIFY_STATE,TRUE,0)||
           !DuplicateHandle(GetCurrentProcess(),ack.value,GetCurrentProcess(),&child_ack.value,SYNCHRONIZE,TRUE,0))
            fail("Create media streaming events");
        handles.push_back(child_page_ready.value);handles.push_back(child_ack.value);
    }
    SIZE_T attribute_size{};
    InitializeProcThreadAttributeList(nullptr,isolated?3u:2u,0,&attribute_size);
    if(!attribute_size)fail("Size decoder handle list");
    Attributes attributes;
    attributes.storage.resize(attribute_size);
    auto* list=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.storage.data());
    if(!InitializeProcThreadAttributeList(list,isolated?3u:2u,0,&attribute_size))fail("Initialize decoder handle list");
    attributes.value=list;
    if(!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles.data(),sizeof(HANDLE)*handles.size(),
        nullptr,nullptr))fail("Restrict inherited handles");
    SECURITY_CAPABILITIES capabilities{};
    if(isolated){
        capabilities.AppContainerSid=profile.sid;
        if(!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
            &capabilities,sizeof(capabilities),nullptr,nullptr))fail("Configure isolated decoder identity");
    }
    Handle job{CreateJobObjectW(nullptr,nullptr)};
    if(!job.value)fail("Create decoder job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS|JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    info.BasicLimitInformation.ActiveProcessLimit=1;
    info.ProcessMemoryLimit=limits.memory_bytes;
    if(!SetInformationJobObject(job.value,JobObjectExtendedLimitInformation,&info,sizeof(info)))
        fail("Configure decoder job");
    // Assign the job atomically at process creation. This closes the orphan
    // window between CreateProcess and AssignProcessToJobObject.
    HANDLE job_list[]{job.value};
    if(!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,job_list,sizeof(job_list),nullptr,nullptr))
        fail("Configure creation-time decoder job");
    Handle cancelled{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    if(!cancelled.value)fail("Create decoder cancellation event");
    std::stop_callback callback(stop,[&]{static_cast<void>(SetEvent(cancelled.value));});
    std::wstring command=L"\""+launch_exe.native()+L"\" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(child_input.value))+L" "+
        std::to_wstring(request_size)+L" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(child_output.value))+L" "+
        std::to_wstring(response_size)+L" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(child_entered.value))+L" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(child_ready.value));
    if(on_page)command+=L" "+std::to_wstring(reinterpret_cast<std::uintptr_t>(child_page_ready.value))+L" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(child_ack.value));
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb=sizeof(startup);
    startup.lpAttributeList=list;
    PROCESS_INFORMATION pi{};
    auto environment=clean_environment(launch_work,isolated);
    Handle restricted;
    constexpr DWORD flags=EXTENDED_STARTUPINFO_PRESENT|CREATE_SUSPENDED|DETACHED_PROCESS|CREATE_UNICODE_ENVIRONMENT;
    if(isolated){
        if(!CreateProcessW(launch_exe.c_str(),command.data(),nullptr,nullptr,TRUE,flags,
            environment.data(),launch_work.c_str(),&startup.StartupInfo,&pi))
            fail("Create AppContainer decoder");
    }else{
        make_decoder_token(restricted);
        if(!CreateProcessAsUserW(restricted.value,launch_exe.c_str(),command.data(),nullptr,nullptr,TRUE,
            flags,environment.data(),launch_work.c_str(),&startup.StartupInfo,&pi))
            fail("Create decoder worker");
    }
    Handle process{pi.hProcess},thread{pi.hThread};
    BOOL assigned{};
    if(!IsProcessInJob(process.value,job.value,&assigned)||!assigned){
        TerminateProcess(process.value,1);
        WaitForSingleObject(process.value,5000);
        throw std::runtime_error("Creation-time decoder job assignment not confirmed");
    }
    // Terminate on exceptional controller exits before staged executable
    // handles and profile resources are released.
    struct WorkerCleanup {
        HANDLE job,process;
        ~WorkerCleanup(){
            if(WaitForSingleObject(process,0)!=WAIT_OBJECT_0){
                static_cast<void>(TerminateJobObject(job,1));
                static_cast<void>(WaitForSingleObject(process,5000));
            }
        }
    } cleanup{job.value,process.value};
    if(isolated)verify_container_process(process.value,profile.sid);
    const auto suspend_count=ResumeThread(thread.value);
    if(suspend_count==static_cast<DWORD>(-1))fail("Resume decoder worker");
    if(suspend_count!=1)throw std::runtime_error("Unexpected decoder thread suspend count");
    const HANDLE events[]{cancelled.value,process.value,page_ready.value};
    const auto start=GetTickCount64();
    DWORD wait{};
    for(;;){
        const auto elapsed=GetTickCount64()-start;
        if(elapsed>=limits.timeout_ms){wait=WAIT_TIMEOUT;break;}
        wait=WaitForMultipleObjects(on_page?3u:2u,events,FALSE,static_cast<DWORD>(limits.timeout_ms-elapsed));
        if(!on_page||wait!=WAIT_OBJECT_0+2)break;
        if(stop.stop_requested())throw Cancelled{};
        const std::span<const std::byte> raw(static_cast<const std::byte*>(out.value),response_size);
        const auto page=open_frame(raw,response_kind);
        if(page.size()<request_nonce_bytes||!std::equal(nonce.begin(),nonce.end(),page.begin())||
           page.size()-request_nonce_bytes>output_limit)
            throw std::runtime_error("Invalid continuous media page frame");
        // Copy and validate before acknowledging reuse of the shared mapping.
        const std::vector<std::byte> stable(page.begin()+request_nonce_bytes,page.end());
        on_page(stable);
        if(!SetEvent(ack.value))fail("Acknowledge media page");
    }
    if(wait==WAIT_TIMEOUT||wait==WAIT_OBJECT_0){
        if(!TerminateJobObject(job.value,1)||WaitForSingleObject(process.value,5000)!=WAIT_OBJECT_0)
            throw std::runtime_error("Decoder termination not confirmed");
        if(wait==WAIT_OBJECT_0)throw Cancelled{};
        const bool began=WaitForSingleObject(entered.value,0)==WAIT_OBJECT_0;
        const bool initialized=WaitForSingleObject(ready.value,0)==WAIT_OBJECT_0;
        throw std::runtime_error(initialized?"Decoder timed out after initialization":
            began?"Decoder timed out during security or IPC initialization":
                  "Decoder timed out before entering worker main");
    }
    if(wait!=WAIT_OBJECT_0+1)fail("Wait for decoder");
    DWORD code{};
    if(!GetExitCodeProcess(process.value,&code))fail("Read decoder exit code");
    if(code!=0){
        std::string detail;
        if((response_kind==video_response_kind||response_kind==rgb_frame_kind||response_kind==sequence::response_kind||response_kind==native_tiff::response_kind||response_kind==native_exr::response_kind||response_kind==native_raw::response_kind)&&code==3){
            try{
                const std::span<const std::byte> raw(static_cast<const std::byte*>(out.value),response_size);
                const auto error=open_frame(raw,worker_error_kind);
                if(error.size()>request_nonce_bytes&&error.size()<=request_nonce_bytes+256&&
                   std::equal(nonce.begin(),nonce.end(),error.begin())){
                    for(const auto value:error.subspan(request_nonce_bytes)){
                        const auto c=std::to_integer<unsigned>(value);
                        detail.push_back(c>=32&&c<127?static_cast<char>(c):'?');
                    }
                }
            }catch(const std::exception&){}
        }
        if(response_kind==video_response_kind&&code==3&&detail==VideoSamplingCadenceUnavailable::message)
            throw VideoSamplingCadenceUnavailable{};
        throw std::runtime_error("Decoder exited with code "+std::to_string(code)+(detail.empty()?"":": "+detail));
    }
    if(stop.stop_requested())throw Cancelled{};
    if(WaitForSingleObject(entered.value,0)!=WAIT_OBJECT_0||WaitForSingleObject(ready.value,0)!=WAIT_OBJECT_0)
        throw std::runtime_error("Decoder exited without startup acknowledgement");
    const std::span<const std::byte> response(static_cast<const std::byte*>(out.value),response_size);
    const auto frame=open_frame(response,response_kind);
    if(frame.size()<request_nonce_bytes||!std::equal(nonce.begin(),nonce.end(),frame.begin()))
        throw std::runtime_error("Decoder response does not match request");
    const auto payload=frame.subspan(request_nonce_bytes);
    if(payload.size()>output_limit+8)throw std::runtime_error("Worker response exceeds limit");
    std::vector<std::byte> result(payload.begin(),payload.end());
    if(isolated){staged_reader.reset();profile.cleanup();}
    return result;
#else
    static_cast<void>(executable);static_cast<void>(expected);static_cast<void>(workspace);
    static_cast<void>(request_kind);static_cast<void>(response_kind);static_cast<void>(source_handle);static_cast<void>(on_page);
    throw std::runtime_error("Native decoder IPC requires Windows");
#endif
}
}
sequence::Summary sequence::visit_in_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    std::span<const std::byte> input,const std::function<void(const PageView&)>& sink,
    std::size_t page_limit,WorkerLimits worker_limits,std::stop_token stop,bool managed){
    if(!sink||page_limit<page_header+8||page_limit>bmp_ipc_limit||
       worker_limits.isolation!=WorkerIsolation::app_container)
        throw std::invalid_argument("Sequence requires bounded AppContainer streaming");
    Limits limits;
    limits.max_input_bytes=bmp_ipc_limit;
    limits.max_canvas_pixels=std::min<std::uint64_t>(limits.max_canvas_pixels,
        (page_limit-page_header)/8);
    Kind kind{};
    std::uint32_t count{},width{},height{};
    PageBudget budget(limits);
    const auto result=exchange_worker(executable,expected,workspace,input,page_limit,worker_limits,stop,
        managed?managed_request_kind:request_kind,response_kind,0,[&](std::span<const std::byte> raw){
            const auto page=read_page(raw,limits);
            if(managed!=(page.color!=FrameColor::native))throw std::runtime_error("Sequence color policy mismatch");
            if(page.index!=count)throw std::runtime_error("Sequence page order mismatch");
            if(!count){kind=page.kind;width=page.width;height=page.height;}
            if(page.kind!=kind||(kind==Kind::animation&&(page.width!=width||page.height!=height)))
                throw std::runtime_error("Sequence page geometry or kind changed");
            static_cast<void>(budget.accept(page.width,page.height));
            if(stop.stop_requested())throw Cancelled{};
            sink(page);
            ++count;
        });
    const auto summary=read_summary(result,limits);
    if(summary.frames!=count||summary.kind!=kind||
       (kind==Kind::animation&&(summary.width!=width||summary.height!=height)))
        throw std::runtime_error("Sequence completion does not match streamed pages");
    return summary;
}
std::uint32_t native_tiff::visit_in_worker(const std::filesystem::path& worker,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::function<void(const BlockView&)>& sink,
    WorkerLimits limits,std::stop_token stop,std::uint32_t codec){
    if(!valid_codec(codec)||!sink||limits.isolation!=WorkerIsolation::app_container)
        throw std::invalid_argument("Typed TIFF requires isolated streaming");
#ifdef _WIN32
    if(stop.stop_requested())throw Cancelled{};
    FileReader reader(source);
    const auto before=reader.identity();
    if(before.size<8||before.size>Limits{}.source_bytes)throw std::invalid_argument("Typed TIFF source size");
    Handle held{reinterpret_cast<HANDLE>(reader.duplicate_worker_read_handle())};
    const auto value=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(held.value));
    std::array<std::byte,request_bytes> request{};
    wire_write(request,0,version);
    wire_write(request,4,static_cast<std::uint32_t>(value));
    wire_write(request,8,static_cast<std::uint32_t>(value>>32));
    wire_write(request,12,static_cast<std::uint32_t>(before.size));
    wire_write(request,16,static_cast<std::uint32_t>(before.size>>32));
    wire_write(request,20,codec);
    Coverage coverage;
    const auto result=exchange_worker(worker,expected,workspace,request,block_header+max_chunk_bytes,
        limits,stop,request_kind,response_kind,reinterpret_cast<std::uintptr_t>(held.value),
        [&](std::span<const std::byte> raw){
            const auto block=read_block(raw);
            coverage.accept(block);
            if(stop.stop_requested())throw Cancelled{};
            sink(block);
        });
    coverage.finish(result);
    if(stop.stop_requested())throw Cancelled{};
    if(reader.identity()!=before)throw std::runtime_error("Typed TIFF source changed");
    return coverage.pages();
#else
    static_cast<void>(worker);static_cast<void>(expected);static_cast<void>(workspace);
    static_cast<void>(source);static_cast<void>(stop);static_cast<void>(codec);
    throw std::runtime_error("Typed TIFF worker requires Windows");
#endif
}
native_exr::Summary native_exr::visit_in_worker(const std::filesystem::path& worker,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::function<void(const Block&)>& sink,
    WorkerLimits limits,std::stop_token stop){
    if(!sink||limits.isolation!=WorkerIsolation::app_container)
        throw std::invalid_argument("Native EXR requires AppContainer streaming");
#if defined(_WIN32) && defined(MEDIA_PROFESSIONAL_CODECS)
    if(stop.stop_requested())throw Cancelled{};
    FileReader reader(source);
    const auto before=reader.identity();
    if(before.size<8||before.size>16ull*1024*1024*1024)
        throw std::invalid_argument("Native EXR source size");
    Handle held{reinterpret_cast<HANDLE>(reader.duplicate_worker_read_handle())};
    const auto value=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(held.value));
    std::array<std::byte,request_bytes> request{};
    wire_write(request,0,version);
    wire_write(request,4,static_cast<std::uint32_t>(value));
    wire_write(request,8,static_cast<std::uint32_t>(value>>32));
    wire_write(request,12,static_cast<std::uint32_t>(before.size));
    wire_write(request,16,static_cast<std::uint32_t>(before.size>>32));
    Coverage coverage;
    const auto footer=exchange_worker(worker,expected,workspace,request,header_bytes+255+sample_bytes_limit,
        limits,stop,request_kind,response_kind,reinterpret_cast<std::uintptr_t>(held.value),
        [&](std::span<const std::byte> raw){
            const auto block=read_block(raw);coverage.accept(block);
            if(stop.stop_requested())throw Cancelled{};
            sink(block);
        });
    const auto summary=coverage.finish(footer);
    if(reader.identity()!=before||stop.stop_requested())throw std::runtime_error("EXR source changed or cancelled");
    return summary;
#else
    static_cast<void>(worker);static_cast<void>(expected);static_cast<void>(workspace);
    static_cast<void>(source);static_cast<void>(stop);
    throw std::runtime_error("Professional native EXR worker unavailable");
#endif
}
native_raw::Metadata native_raw::visit_in_worker(const std::filesystem::path& worker,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    const std::filesystem::path& source,const std::function<void(const Metadata&,const Block&)>& sink,
    WorkerLimits limits,std::stop_token stop){
    if(!sink||limits.isolation!=WorkerIsolation::app_container)
        throw std::invalid_argument("Native RAW requires AppContainer streaming");
#if defined(_WIN32) && defined(MEDIA_PROFESSIONAL_CODECS)
    if(stop.stop_requested())throw Cancelled{};
    FileReader reader(source);
    const auto before=reader.identity();
    if(before.size<16||before.size>source_limit)throw std::invalid_argument("Native RAW source size");
    Handle held{reinterpret_cast<HANDLE>(reader.duplicate_worker_read_handle())};
    const auto value=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(held.value));
    std::array<std::byte,request_bytes> request{};
    wire_write(request,0,version);wire_write(request,4,static_cast<std::uint32_t>(value));
    wire_write(request,8,static_cast<std::uint32_t>(value>>32));
    wire_write(request,12,static_cast<std::uint32_t>(before.size));
    wire_write(request,16,static_cast<std::uint32_t>(before.size>>32));
    Coverage coverage;
    const auto footer=exchange_worker(worker,expected,workspace,request,block_header+chunk_bytes,
        limits,stop,request_kind,response_kind,reinterpret_cast<std::uintptr_t>(held.value),
        [&](std::span<const std::byte> payload){
            if(stop.stop_requested())throw Cancelled{};
            if(wire_read(payload,4)==1)coverage.initialize(payload);
            else {const auto block=coverage.accept(payload);sink(coverage.metadata(),block);}
        });
    coverage.finish(footer);
    if(reader.identity()!=before||stop.stop_requested())throw std::runtime_error("RAW source changed or cancelled");
    return coverage.metadata();
#else
    static_cast<void>(worker);static_cast<void>(expected);static_cast<void>(workspace);
    static_cast<void>(source);static_cast<void>(stop);
    throw std::runtime_error("Professional RAW mosaic worker unavailable");
#endif
}
DecodedImage decode_bmp_in_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    std::span<const std::byte> input,std::size_t output_limit,WorkerLimits limits,std::stop_token stop,bool color_managed,bool raw_image){
    if(color_managed&&raw_image)throw std::invalid_argument("Conflicting image decode modes");
    if((color_managed||raw_image)&&limits.isolation!=WorkerIsolation::app_container)
        throw std::invalid_argument("Color-managed image decode requires AppContainer");
    auto frame=exchange_worker(executable,expected,workspace,input,output_limit,limits,stop,
        raw_image?raw_image_request_kind:color_managed?color_managed_request_kind:bmp_request_kind,rgb_frame_kind);
    if(frame.size()<8)throw std::runtime_error("Missing image response geometry");
    const auto w=wire_read(frame,0),h=wire_read(frame,4);
    const auto bytes=frame.size()-8;
    if(!w||!h||w>8192||h>8192||static_cast<std::uint64_t>(w)*h*3!=bytes||bytes>output_limit)
        throw std::runtime_error("Invalid decoder response");
    frame.erase(frame.begin(),frame.begin()+8);
    return {{w,h,bytes},std::move(frame)};
}
namespace {
VideoPage video_page_impl(const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const std::filesystem::path& workspace,const std::filesystem::path& source,unsigned period,
    unsigned first,unsigned count,bool paged,WorkerLimits limits,std::stop_token stop){
    if(!count||count>video_sample_limit||first>=video_timeline_limit||count>video_timeline_limit-first)
        throw std::invalid_argument("Invalid page extent");
    if(!video_period_supported(period))throw std::invalid_argument("Unsupported video sample period");
    if(stop.stop_requested())throw Cancelled{};
#ifdef _WIN32
    FileReader reader(source);
    const auto before=reader.identity();
    if(before.size<12||before.size>video_source_size_limit)throw std::invalid_argument("Video size exceeds policy");
    Handle held{reinterpret_cast<HANDLE>(reader.duplicate_worker_read_handle())};
    const auto value=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(held.value));
    std::array<std::byte,video_request_bytes> request{};
    wire_write(request,0,period);wire_write(request,4,count);
    wire_write(request,8,static_cast<std::uint32_t>(value));
    wire_write(request,12,static_cast<std::uint32_t>(value>>32));
    wire_write(request,16,static_cast<std::uint32_t>(before.size));
    wire_write(request,20,static_cast<std::uint32_t>(before.size>>32));
    wire_write(request,24,video_wire_version);
    wire_write(request,28,first);wire_write(request,32,paged?1u:0u);
    auto payload=exchange_worker(worker,artifact,workspace,request,4+static_cast<std::size_t>(count)*video_sample_wire_bytes,
        limits,stop,video_request_kind,video_response_kind,reinterpret_cast<std::uintptr_t>(held.value));
    if(reader.identity()!=before)throw std::runtime_error("Video changed during decoding");
    if(stop.stop_requested())throw Cancelled{};
    const auto header=wire_read(payload,0);
    const bool more=(header&video_more_flag)!=0;
    const auto actual=header&~video_more_flag;
    if(actual>count||(more&&(!paged||actual!=count)))throw std::runtime_error("Invalid video page completion");
    wire_write(payload,0,actual);
    return {before,parse_video_samples(payload,period,first),more};
#else
    static_cast<void>(worker);static_cast<void>(artifact);static_cast<void>(workspace);
    static_cast<void>(source);static_cast<void>(limits);static_cast<void>(paged);
    throw std::runtime_error("Native video decoding requires Windows");
#endif
}
}
VideoObservation observe_video(const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const std::filesystem::path& workspace,const std::filesystem::path& source,unsigned period,
    WorkerLimits limits,std::stop_token stop){
    auto page=video_page_impl(worker,artifact,workspace,source,period,0,static_cast<unsigned>(video_sample_limit),false,limits,stop);
    return {page.identity,period,std::move(page.samples)};
}
VideoPage observe_video_page(const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const std::filesystem::path& workspace,const std::filesystem::path& source,unsigned period,
    unsigned first,unsigned count,WorkerLimits limits,std::stop_token stop){
    return video_page_impl(worker,artifact,workspace,source,period,first,count,true,limits,stop);
}
VideoStreamSummary stream_video_pages(const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const std::filesystem::path& workspace,const std::filesystem::path& source,unsigned period,
    unsigned total_budget,unsigned page_capacity,const VideoPageVisitor& visitor,WorkerLimits limits,std::stop_token stop,bool full_quality,bool full_geometry){
    if((full_quality&&full_geometry)||(period==video_all_frames_period&&!full_quality))throw std::invalid_argument("Conflicting video stream modes");
    if(!total_budget||total_budget>video_timeline_limit||!page_capacity||page_capacity>video_sample_limit||!visitor)
        throw std::invalid_argument("Invalid streaming policy");
#ifdef _WIN32
    if(!video_period_supported(period)&&period!=video_all_frames_period)throw std::invalid_argument("Unsupported video sample period");
    FileReader reader(source);
    const auto before=reader.identity();
    if(before.size<12||before.size>video_source_size_limit)throw std::invalid_argument("Video size exceeds policy");
    Handle held{reinterpret_cast<HANDLE>(reader.duplicate_worker_read_handle())};
    const auto value=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(held.value));
    const auto count=std::min(page_capacity,total_budget);
    std::array<std::byte,video_request_bytes> request{};
    wire_write(request,0,period);wire_write(request,4,count);
    wire_write(request,8,static_cast<std::uint32_t>(value));wire_write(request,12,static_cast<std::uint32_t>(value>>32));
    wire_write(request,16,static_cast<std::uint32_t>(before.size));wire_write(request,20,static_cast<std::uint32_t>(before.size>>32));
    wire_write(request,24,video_wire_version);wire_write(request,28,0);wire_write(request,32,period==video_all_frames_period?video_all_frames_mode:full_geometry?6u:full_quality?4u:2u);
    const auto stride=period==video_all_frames_period?video_all_frames_wire_bytes:full_geometry?video_geometry_sample_wire_bytes:video_sample_wire_bytes;
    VideoStreamSummary result{before,0,0,period};
    std::uint32_t last{};
    const auto append=[&](std::span<const std::byte> input,bool more){
        if(reader.identity()!=before)throw std::runtime_error("Video changed during continuous decoding");
        const auto header=wire_read(input,0),actual=header&~video_more_flag;
        if(((header&video_more_flag)!=0)!=more||!actual||actual>count||
           (more&&actual!=count)||actual>total_budget-result.samples)
            throw std::runtime_error("Invalid continuous page or timeline budget");
        std::vector<std::byte> payload(input.begin(),input.end());wire_write(payload,0,actual);
        auto page=parse_video_samples(payload,period,static_cast<unsigned>(result.samples),full_geometry);
        if(result.samples&&page.front().actual_milliseconds<=last)
            throw std::runtime_error("Continuous timeline not monotone");
        last=page.back().actual_milliseconds;
        for(const auto& sample:page)if(sample.pixel_quality.has_value()!=full_quality||sample.geometry.has_value()!=full_geometry||
            sample.quality_pyramid.has_value()!=(period==video_all_frames_period))
            throw std::runtime_error("Unexpected quality evidence");
        if(more&&result.samples+page.size()==total_budget)throw std::runtime_error("Timeline budget exhausted before EOF");
        if(stop.stop_requested())throw Cancelled{};
        visitor(page);
        result.samples+=page.size();++result.pages;
    };
    const auto final=exchange_worker(worker,artifact,workspace,request,4+static_cast<std::size_t>(count)*stride,
        limits,stop,video_request_kind,video_response_kind,reinterpret_cast<std::uintptr_t>(held.value),
        [&](std::span<const std::byte> page){append(page,true);});
    append(final,false);
    return result;
#else
    static_cast<void>(worker);static_cast<void>(artifact);static_cast<void>(workspace);static_cast<void>(source);
    static_cast<void>(period);static_cast<void>(limits);static_cast<void>(stop);static_cast<void>(full_quality);static_cast<void>(full_geometry);
    throw std::runtime_error("Native video decoding requires Windows");
#endif
}
VideoObservation observe_video_paged(const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const std::filesystem::path& workspace,const std::filesystem::path& source,unsigned period,
    unsigned total_budget,WorkerLimits limits,std::stop_token stop,bool full_geometry){
    VideoObservation result{{},period,{}};
    const auto summary=stream_video_pages(worker,artifact,workspace,source,period,total_budget,
        full_geometry?64u:static_cast<unsigned>(video_sample_limit),[&](std::span<const VideoSample> page){
            result.samples.insert(result.samples.end(),page.begin(),page.end());
        },limits,stop,false,full_geometry);
    result.identity=summary.identity;return result;
}
AvAudit observe_av_audit(const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const std::filesystem::path& workspace,const std::filesystem::path& source,WorkerLimits limits,std::stop_token stop){
    if(limits.isolation!=WorkerIsolation::app_container)throw std::invalid_argument("AV audit requires AppContainer");
#ifdef _WIN32
    FileReader reader(source);const auto before=reader.identity();
    if(before.size<12||before.size>16ull*1024*1024*1024)throw std::invalid_argument("AV audit source size");
    Handle held{reinterpret_cast<HANDLE>(reader.duplicate_worker_read_handle())};
    const auto value=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(held.value));
    std::array<std::byte,video_request_bytes> request{};
    wire_write(request,8,static_cast<std::uint32_t>(value));wire_write(request,12,static_cast<std::uint32_t>(value>>32));
    wire_write(request,16,static_cast<std::uint32_t>(before.size));wire_write(request,20,static_cast<std::uint32_t>(before.size>>32));
    wire_write(request,24,av_audit_version);wire_write(request,32,av_audit_mode);
    const auto payload=exchange_worker(worker,artifact,workspace,request,av_audit_response_limit,
        limits,stop,video_request_kind,video_response_kind,reinterpret_cast<std::uintptr_t>(held.value));
    auto streams=parse_av_audit(payload);
    if(reader.identity()!=before)throw std::runtime_error("AV audit source changed");
    return {before,std::move(streams)};
#else
    static_cast<void>(worker);static_cast<void>(artifact);static_cast<void>(workspace);static_cast<void>(source);static_cast<void>(stop);
    throw std::runtime_error("Native AV audit requires Windows");
#endif
}
AudioObservation observe_audio(const std::filesystem::path& worker,const ArtifactExpectation& artifact,
    const std::filesystem::path& workspace,const std::filesystem::path& source,WorkerLimits limits,std::stop_token stop,unsigned selected_channel){
    if(selected_channel>audio_channel_limit)throw std::invalid_argument("Invalid audio channel selection");
#ifdef _WIN32
    FileReader reader(source);const auto before=reader.identity();
    if(before.size<12||before.size>16ull*1024*1024*1024)throw std::invalid_argument("Audio source size");
    Handle held{reinterpret_cast<HANDLE>(reader.duplicate_worker_read_handle())};
    const auto value=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(held.value));
    std::array<std::byte,video_request_bytes> request{};
    wire_write(request,4,static_cast<std::uint32_t>(audio_frame_limit));
    wire_write(request,8,static_cast<std::uint32_t>(value));wire_write(request,12,static_cast<std::uint32_t>(value>>32));
    wire_write(request,16,static_cast<std::uint32_t>(before.size));wire_write(request,20,static_cast<std::uint32_t>(before.size>>32));
    wire_write(request,24,audio_wire_version);wire_write(request,28,selected_channel);wire_write(request,32,audio_request_mode);
    const auto payload=exchange_worker(worker,artifact,workspace,request,audio_wire_header+audio_frame_limit*audio_wire_frame+audio_quality_bytes,
        limits,stop,video_request_kind,video_response_kind,reinterpret_cast<std::uintptr_t>(held.value));
    auto result=parse_audio_samples(payload);
    if(selected_channel&&result.channels!=1)throw std::runtime_error("Selected audio channel response mismatch");
    if(reader.identity()!=before)throw std::runtime_error("Audio source changed during decoding");
    result.identity=before;return result;
#else
    static_cast<void>(worker);static_cast<void>(artifact);static_cast<void>(workspace);static_cast<void>(source);
    static_cast<void>(limits);static_cast<void>(stop);
    throw std::runtime_error("Native audio decoding requires Windows");
#endif
}
}
