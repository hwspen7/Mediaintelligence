#include "media/bmp_decode.hpp"
#include "media/private_workspace.hpp"
#include "media/path_policy.hpp"
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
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
std::wstring clean_environment(const std::filesystem::path& work){
    wchar_t windows[MAX_PATH+1]{};
    const auto n=GetWindowsDirectoryW(windows,static_cast<UINT>(std::size(windows)));
    if(!n||n>=std::size(windows))fail("Read Windows directory");
    // Sorted explicit Unicode environment. No inherited PATH, credentials,
    // application configuration, user profile or proxy variables.
    std::wstring result=L"PATH="+std::wstring(windows,n)+L"\\System32";
    result.push_back(L'\0');result+=L"SystemRoot="+std::wstring(windows,n);
    result.push_back(L'\0');result+=L"TEMP="+work.native();
    result.push_back(L'\0');result+=L"TMP="+work.native();
    result.push_back(L'\0');result+=L"WINDIR="+std::wstring(windows,n);
    result.push_back(L'\0');result.push_back(L'\0');
    return result;
}
std::uint32_t le(std::span<const std::byte> b,std::size_t offset){
    std::uint32_t result{};
    for(unsigned i=0;i<4;++i)result|=std::to_integer<std::uint32_t>(b[offset+i])<<(8*i);
    return result;
}
}
#endif
DecodedImage decode_bmp_in_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    std::span<const std::byte> input,std::size_t output_limit,WorkerLimits limits,std::stop_token stop){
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
    Handle source{CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,
        static_cast<DWORD>(input.size()),nullptr)};
    Handle target{CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,
        static_cast<DWORD>(response_size),nullptr)};
    if(!source.value||!target.value)fail("Create bounded decoder mappings");
    View in{MapViewOfFile(source.value,FILE_MAP_WRITE,0,0,input.size())};
    View out{MapViewOfFile(target.value,FILE_MAP_READ,0,0,response_size)};
    if(!in.value||!out.value)fail("Map decoder buffers");
    std::copy(input.begin(),input.end(),static_cast<std::byte*>(in.value));
    Handle child_input,child_output;
    if(!DuplicateHandle(GetCurrentProcess(),source.value,GetCurrentProcess(),&child_input.value,
        FILE_MAP_READ,TRUE,0)||!DuplicateHandle(GetCurrentProcess(),target.value,GetCurrentProcess(),
        &child_output.value,FILE_MAP_WRITE,TRUE,0))fail("Create restricted mapping handles");
    HANDLE handles[]{child_input.value,child_output.value};
    SIZE_T attribute_size{};
    InitializeProcThreadAttributeList(nullptr,3,0,&attribute_size);
    if(!attribute_size)fail("Size decoder handle list");
    Attributes attributes;
    attributes.storage.resize(attribute_size);
    auto* list=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.storage.data());
    if(!InitializeProcThreadAttributeList(list,3,0,&attribute_size))fail("Initialize decoder handle list");
    attributes.value=list;
    if(!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),
        nullptr,nullptr))fail("Restrict inherited handles");
    DWORD64 mitigation=PROCESS_CREATION_MITIGATION_POLICY_DEP_ENABLE |
        PROCESS_CREATION_MITIGATION_POLICY_SEHOP_ENABLE |
        PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON |
        PROCESS_CREATION_MITIGATION_POLICY_PROHIBIT_DYNAMIC_CODE_ALWAYS_ON |
        PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON |
        PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_LOW_LABEL_ALWAYS_ON |
        PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_PREFER_SYSTEM32_ALWAYS_ON;
    if(!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY,&mitigation,
        sizeof(mitigation),nullptr,nullptr))fail("Set decoder process mitigations");
    DWORD child_policy=PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
    if(!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY,&child_policy,
        sizeof(child_policy),nullptr,nullptr))fail("Restrict decoder child processes");
    Handle job{CreateJobObjectW(nullptr,nullptr)};
    if(!job.value)fail("Create decoder job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS|JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    info.BasicLimitInformation.ActiveProcessLimit=1;
    info.ProcessMemoryLimit=limits.memory_bytes;
    if(!SetInformationJobObject(job.value,JobObjectExtendedLimitInformation,&info,sizeof(info)))
        fail("Configure decoder job");
    Handle cancelled{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    if(!cancelled.value)fail("Create decoder cancellation event");
    std::stop_callback callback(stop,[&]{static_cast<void>(SetEvent(cancelled.value));});
    std::wstring command=L"\""+exe.native()+L"\" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(child_input.value))+L" "+
        std::to_wstring(input.size())+L" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(child_output.value))+L" "+
        std::to_wstring(response_size);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb=sizeof(startup);
    startup.lpAttributeList=list;
    PROCESS_INFORMATION pi{};
    auto environment=clean_environment(work);
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,
        EXTENDED_STARTUPINFO_PRESENT|CREATE_SUSPENDED|CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,
        environment.data(),work.c_str(),
        &startup.StartupInfo,&pi))fail("Create decoder worker");
    Handle process{pi.hProcess},thread{pi.hThread};
    if(!AssignProcessToJobObject(job.value,process.value)){
        const auto error=GetLastError();
        TerminateProcess(process.value,1);
        WaitForSingleObject(process.value,5000);
        fail("Assign decoder job",error);
    }
    if(ResumeThread(thread.value)==static_cast<DWORD>(-1))fail("Resume decoder worker");
    const HANDLE events[]{cancelled.value,process.value};
    const auto wait=WaitForMultipleObjects(2,events,FALSE,limits.timeout_ms);
    if(wait==WAIT_TIMEOUT||wait==WAIT_OBJECT_0){
        if(!TerminateJobObject(job.value,1)||WaitForSingleObject(process.value,5000)!=WAIT_OBJECT_0)
            throw std::runtime_error("Decoder termination not confirmed");
        if(wait==WAIT_OBJECT_0)throw Cancelled{};
        throw std::runtime_error("Decoder timed out");
    }
    if(wait!=WAIT_OBJECT_0+1)fail("Wait for decoder");
    DWORD code{};
    if(!GetExitCodeProcess(process.value,&code))fail("Read decoder exit code");
    if(code!=0)throw std::runtime_error("Decoder exited with code "+std::to_string(code));
    if(stop.stop_requested())throw Cancelled{};
    const std::span<const std::byte> response(static_cast<const std::byte*>(out.value),response_size);
    const auto w=le(response,4),h=le(response,8),bytes=le(response,12);
    if(le(response,0)!=0x424d5052u||!w||!h||w>8192||h>8192||
       static_cast<std::uint64_t>(w)*h*3!=bytes||bytes>output_limit)
        throw std::runtime_error("Invalid decoder response");
    const auto payload=response.subspan(bmp_response_header,bytes);
    return {{w,h,bytes},std::vector<std::byte>(payload.begin(),payload.end())};
#else
    static_cast<void>(executable);static_cast<void>(expected);static_cast<void>(workspace);
    throw std::runtime_error("Native decoder IPC requires Windows");
#endif
}
}
