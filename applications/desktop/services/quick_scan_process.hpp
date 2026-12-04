#pragma once
#include "quick_scan_authority.hpp"
#include <QFile>
#include <QDir>
#include <vector>
#include <cstddef>
#include <string>
#ifdef Q_OS_WIN
namespace quick_scan_process {
struct Handle{
    HANDLE h{};
    ~Handle(){if(h&&h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    Handle()=default;
    explicit Handle(HANDLE value):h(value){}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
};
inline QByteArray read_request(){
    const HANDLE input=GetStdHandle(STD_INPUT_HANDLE);
    if(!input||input==INVALID_HANDLE_VALUE||GetFileType(input)!=FILE_TYPE_PIPE)return {};
    QByteArray result;
    char buffer[4096];
    const auto started=GetTickCount64();
    for(;;){
        if(GetTickCount64()-started>5000)return {};
        DWORD ready{};
        if(!PeekNamedPipe(input,nullptr,0,nullptr,&ready,nullptr)){
            if(GetLastError()==ERROR_BROKEN_PIPE)break;
            return {};
        }
        if(!ready){Sleep(10);continue;}
        DWORD n{};
        if(!ReadFile(input,buffer,qMin<DWORD>(ready,static_cast<DWORD>(sizeof(buffer))),&n,nullptr)){
            if(GetLastError()==ERROR_BROKEN_PIPE)break;
            return {};
        }
        if(!n)break;
        if(result.size()+static_cast<qsizetype>(n)>quick_scan_authority::max_request)return {};
        result.append(buffer,static_cast<qsizetype>(n));
    }
    return result;
}
inline bool write_all(HANDLE pipe,const QByteArray& bytes){
    qsizetype offset=0;
    while(offset<bytes.size()){
        DWORD n{};
        if(!WriteFile(pipe,bytes.constData()+offset,static_cast<DWORD>(bytes.size()-offset),&n,nullptr)||!n)return false;
        offset+=n;
    }
    return true;
}
inline bool restricted_worker(){
    Handle token;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token.h))return false;
    if(!IsTokenRestricted(token.h))return false;
    DWORD bytes{};
    GetTokenInformation(token.h,TokenIntegrityLevel,nullptr,0,&bytes);
    if(!bytes||bytes>4096)return false;
    std::vector<std::max_align_t> data((bytes+sizeof(std::max_align_t)-1)/sizeof(std::max_align_t));
    if(!GetTokenInformation(token.h,TokenIntegrityLevel,data.data(),bytes,&bytes))return false;
    const auto sid=reinterpret_cast<TOKEN_MANDATORY_LABEL*>(data.data())->Label.Sid;
    if(!IsValidSid(sid)||*GetSidSubAuthority(sid,*GetSidSubAuthorityCount(sid)-1)>SECURITY_MANDATORY_LOW_RID)return false;
    DWORD size{};
    TOKEN_ELEVATION elevation{};
    if(!GetTokenInformation(token.h,TokenElevation,&elevation,sizeof(elevation),&size)||elevation.TokenIsElevated)return false;
    BOOL in_job=FALSE;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
    constexpr DWORD required=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS|
        JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_JOB_MEMORY|JOB_OBJECT_LIMIT_PROCESS_TIME;
    return IsProcessInJob(GetCurrentProcess(),nullptr,&in_job)&&in_job&&
        QueryInformationJobObject(nullptr,JobObjectExtendedLimitInformation,&limit,static_cast<DWORD>(sizeof(limit)),nullptr)&&
        (limit.BasicLimitInformation.LimitFlags&required)==required&&limit.BasicLimitInformation.ActiveProcessLimit==1&&
        limit.ProcessMemoryLimit<=192u*1024u*1024u&&limit.JobMemoryLimit<=192u*1024u*1024u&&
        QueryInformationJobObject(nullptr,JobObjectCpuRateControlInformation,&cpu,static_cast<DWORD>(sizeof(cpu)),nullptr)&&
        (cpu.ControlFlags&(JOB_OBJECT_CPU_RATE_CONTROL_ENABLE|JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP))==
            (JOB_OBJECT_CPU_RATE_CONTROL_ENABLE|JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP)&&cpu.CpuRate<=1000;
}
inline bool restricted_token(Handle& restricted){
    Handle source;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY|TOKEN_DUPLICATE|TOKEN_ASSIGN_PRIMARY|TOKEN_ADJUST_DEFAULT,&source.h))return false;
    // Disable the Administrators group explicitly, even if launched elevated.
    BYTE admin[SECURITY_MAX_SID_SIZE]{};
    DWORD admin_size=sizeof(admin);
    if(!CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,admin,&admin_size))return false;
    SID_AND_ATTRIBUTES disabled{admin,0};
    BYTE world[SECURITY_MAX_SID_SIZE]{};
    DWORD world_size=sizeof(world);
    if(!CreateWellKnownSid(WinWorldSid,nullptr,world,&world_size))return false;
    SID_AND_ATTRIBUTES restricting{world,0};
    if(!CreateRestrictedToken(source.h,DISABLE_MAX_PRIVILEGE|LUA_TOKEN|WRITE_RESTRICTED,1,&disabled,0,nullptr,
        1,&restricting,&restricted.h))return false;
    PSID low{};
    if(!ConvertStringSidToSidW(L"S-1-16-4096",&low))return false;
    TOKEN_MANDATORY_LABEL label{{low,SE_GROUP_INTEGRITY}};
    const BOOL ok=SetTokenInformation(restricted.h,TokenIntegrityLevel,&label,
        static_cast<DWORD>(sizeof(label)+GetLengthSid(low)));
    LocalFree(low);
    return ok!=FALSE;
}
inline bool configure_job(HANDLE job){
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS|JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_JOB_MEMORY|
        JOB_OBJECT_LIMIT_PRIORITY_CLASS|JOB_OBJECT_LIMIT_PROCESS_TIME;
    limit.BasicLimitInformation.ActiveProcessLimit=1;
    limit.BasicLimitInformation.PriorityClass=BELOW_NORMAL_PRIORITY_CLASS;
    limit.BasicLimitInformation.PerProcessUserTimeLimit.QuadPart=30LL*10000000;
    limit.ProcessMemoryLimit=192u*1024u*1024u;limit.JobMemoryLimit=192u*1024u*1024u;
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
    cpu.ControlFlags=JOB_OBJECT_CPU_RATE_CONTROL_ENABLE|JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
    cpu.CpuRate=1000; // 10% of total machine CPU capacity
    return SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limit,static_cast<DWORD>(sizeof(limit)))&&
        SetInformationJobObject(job,JobObjectCpuRateControlInformation,&cpu,static_cast<DWORD>(sizeof(cpu)));
}
inline std::wstring job_name(const QString& run_id){
    if(QUuid(run_id).isNull())return {};
    return (QStringLiteral("Local\\MediaIntelligence.QuickScan.")+run_id).toStdWString();
}
inline bool drain_job(HANDLE job,DWORD milliseconds){
    if(!job)return true;
    const auto started=GetTickCount64();
    do{
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        if(!QueryInformationJobObject(job,JobObjectBasicAccountingInformation,&accounting,
            static_cast<DWORD>(sizeof(accounting)),nullptr))return false;
        if(!accounting.ActiveProcesses)return true;
        Sleep(10);
    }while(GetTickCount64()-started<milliseconds);
    return false;
}
inline int launch(const QByteArray& request,bool probe=false){
    // No unrestricted fallback: the worker is suspended until its job is set.
    if(!probe&&!quick_scan_authority::claim(QJsonDocument::fromJson(request).object()))return 2;
    if(probe&&request.isEmpty())return 2;
    Handle restricted;
    if(!restricted_token(restricted))return 4;
    const auto name=probe?std::wstring{}:job_name(QJsonDocument::fromJson(request).object().value("run_id").toString());
    if(!probe&&name.empty())return 2;
    Handle job(CreateJobObjectW(nullptr,name.empty()?nullptr:name.c_str()));
    if(!job.h||GetLastError()==ERROR_ALREADY_EXISTS||!configure_job(job.h))return 4;
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    Handle input_read,input_write;
    if(!CreatePipe(&input_read.h,&input_write.h,&inheritable,65536)||
        !SetHandleInformation(input_write.h,HANDLE_FLAG_INHERIT,0))return 4;
    Handle output,error;
    const auto duplicate=[&](DWORD which,Handle& target){
        return DuplicateHandle(GetCurrentProcess(),GetStdHandle(which),GetCurrentProcess(),
            &target.h,0,TRUE,DUPLICATE_SAME_ACCESS)!=FALSE;
    };
    if(!duplicate(STD_OUTPUT_HANDLE,output)||!duplicate(STD_ERROR_HANDLE,error))return 4;
    SIZE_T bytes{};
    InitializeProcThreadAttributeList(nullptr,3,0,&bytes);
    if(!bytes)return 4;
    std::vector<std::max_align_t> storage((bytes+sizeof(std::max_align_t)-1)/sizeof(std::max_align_t));
    auto* attributes=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if(!InitializeProcThreadAttributeList(attributes,3,0,&bytes))return 4;
    struct Attributes{LPPROC_THREAD_ATTRIBUTE_LIST p;~Attributes(){DeleteProcThreadAttributeList(p);}} cleanup{attributes};
    HANDLE handles[]{input_read.h,output.h,error.h};
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr))return 4;
    HANDLE jobs[]{job.h};
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,jobs,sizeof(jobs),nullptr,nullptr))return 4;
    DWORD64 mitigation=PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON|
        PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON;
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY,&mitigation,sizeof(mitigation),nullptr,nullptr))return 4;
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb=sizeof(startup);
    startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput=input_read.h;startup.StartupInfo.hStdOutput=output.h;startup.StartupInfo.hStdError=error.h;
    startup.lpAttributeList=attributes;
    PROCESS_INFORMATION process{};
    const auto executable=QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    auto command=std::wstring(L"\"")+executable+(probe?L"\" --quick-scan-probe-worker":L"\" --quick-scan-worker");
    if(!CreateProcessAsUserW(restricted.h,executable.c_str(),command.data(),nullptr,nullptr,TRUE,
        CREATE_SUSPENDED|CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT|BELOW_NORMAL_PRIORITY_CLASS,
        nullptr,nullptr,&startup.StartupInfo,&process))return 4;
    Handle child(process.hProcess),thread(process.hThread);
    BOOL assigned=FALSE;
    if(!IsProcessInJob(child.h,job.h,&assigned)||!assigned||!write_all(input_write.h,request)){
        TerminateProcess(child.h,4);WaitForSingleObject(child.h,5000);return 4;
    }
    CloseHandle(input_write.h);input_write.h=nullptr;
    if(ResumeThread(thread.h)==static_cast<DWORD>(-1)){
        TerminateJobObject(job.h,4);WaitForSingleObject(child.h,5000);return 4;
    }
    const auto wait=WaitForSingleObject(child.h,70000);
    if(wait!=WAIT_OBJECT_0){TerminateJobObject(job.h,4);WaitForSingleObject(child.h,5000);return 4;}
    DWORD code{};
    return GetExitCodeProcess(child.h,&code)&&code<=4?static_cast<int>(code):4;
}
}
#endif
