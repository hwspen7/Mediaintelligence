#include "system_security/worker_containment.hpp"
#include "system_security/path_policy.hpp"
#include "system_security/private_workspace.hpp"
#include <algorithm>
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
struct Handle{
    HANDLE value{};
    ~Handle(){if(value && value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
};
[[noreturn]] void fail(const char* message,DWORD code=GetLastError()){
    throw std::system_error(static_cast<int>(code),std::system_category(),message);
}
}
#endif
WorkerResult run_contained_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected,const std::filesystem::path& working_directory,
    const std::string& mode,WorkerLimits limits,std::stop_token stop){
    if(mode.empty()||mode.size()>64||!std::ranges::all_of(mode,[](char c){
        return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_';
    }) || limits.memory_bytes<16*1024*1024 || !limits.timeout_ms || limits.timeout_ms>600000)
        throw std::invalid_argument("Invalid worker policy");
    if(stop.stop_requested())return {WorkerOutcome::cancelled,0};
#ifdef _WIN32
    const auto exe=checked_absolute_path(executable),work=checked_absolute_path(working_directory);
    verify_private_workspace(work);
    FileReader held(exe);
    const auto verified=verify_artifact(exe,expected,stop);
    if(held.identity()!=verified.identity)throw std::runtime_error("Worker changed during verification");
    Handle job{CreateJobObjectW(nullptr,nullptr)};
    if(!job.value)fail("Create worker job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS|JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    info.BasicLimitInformation.ActiveProcessLimit=1;
    info.ProcessMemoryLimit=limits.memory_bytes;
    if(!SetInformationJobObject(job.value,JobObjectExtendedLimitInformation,&info,sizeof(info)))
        fail("Configure worker job");
    Handle cancelled{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    if(!cancelled.value)fail("Create worker cancellation event");
    std::stop_callback callback(stop,[&]{static_cast<void>(SetEvent(cancelled.value));});
    std::wstring command=L"\""+exe.native()+L"\" "+std::wstring(mode.begin(),mode.end());
    STARTUPINFOW startup{};
    startup.cb=sizeof(startup);
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,
        CREATE_SUSPENDED|CREATE_NO_WINDOW,nullptr,work.c_str(),&startup,&pi))
        fail("Create contained worker");
    Handle process{pi.hProcess},thread{pi.hThread};
    if(!AssignProcessToJobObject(job.value,process.value)){
        const auto error=GetLastError();
        TerminateProcess(process.value,1);
        WaitForSingleObject(process.value,INFINITE);
        fail("Assign worker job",error);
    }
    if(ResumeThread(thread.value)==static_cast<DWORD>(-1))fail("Resume worker");
    const HANDLE events[]{cancelled.value,process.value};
    const auto wait=WaitForMultipleObjects(2,events,FALSE,limits.timeout_ms);
    if(wait==WAIT_TIMEOUT||wait==WAIT_OBJECT_0){
        if(!TerminateJobObject(job.value,1))fail("Terminate worker job");
        if(WaitForSingleObject(process.value,5000)!=WAIT_OBJECT_0)
            throw std::runtime_error("Worker termination not confirmed");
        return {wait==WAIT_TIMEOUT?WorkerOutcome::timed_out:WorkerOutcome::cancelled,1};
    }
    if(wait!=WAIT_OBJECT_0+1)fail("Wait for worker");
    DWORD code{};
    if(!GetExitCodeProcess(process.value,&code))fail("Read worker exit code");
    return {WorkerOutcome::exited,code};
#else
    static_cast<void>(executable);static_cast<void>(expected);static_cast<void>(working_directory);
    throw std::runtime_error("Native worker containment requires Windows");
#endif
}
}
