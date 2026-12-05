#pragma once
#include "quick_scan_authority.hpp"
#include <QFile>
#include <QDir>
#include <vector>
#include <cstddef>
#include <string>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QRegularExpression>
#include <cstdint>
#include <array>
#include <cstring>
#include <userenv.h>
#include <objbase.h>
#include "../../../interfaces/storage_engine/quick_scan_protocol.hpp"
#ifdef Q_OS_WIN
namespace quick_scan_process {
// Diagnostics are deliberately path-free and never print consent or file data.
inline bool fail(const char* stage,DWORD code=GetLastError()){
    const auto message=QByteArray("Quick Scan: ")+stage+"; code="+QByteArray::number(static_cast<qulonglong>(code))+"\r\n";
    const auto stream=GetStdHandle(STD_ERROR_HANDLE);DWORD written{};
    if(stream&&stream!=INVALID_HANDLE_VALUE)WriteFile(stream,message.constData(),static_cast<DWORD>(message.size()),&written,nullptr);
    return false;
}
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
    if(!IsTokenRestricted(token.h))return fail("broker token is not restricted",ERROR_ACCESS_DENIED);
    DWORD bytes{};
    GetTokenInformation(token.h,TokenIntegrityLevel,nullptr,0,&bytes);
    if(!bytes||bytes>4096)return false;
    std::vector<std::max_align_t> data((bytes+sizeof(std::max_align_t)-1)/sizeof(std::max_align_t));
    if(!GetTokenInformation(token.h,TokenIntegrityLevel,data.data(),bytes,&bytes))return false;
    const auto sid=reinterpret_cast<TOKEN_MANDATORY_LABEL*>(data.data())->Label.Sid;
    if(!IsValidSid(sid)||*GetSidSubAuthority(sid,*GetSidSubAuthorityCount(sid)-1)>SECURITY_MANDATORY_LOW_RID)return fail("broker integrity level",ERROR_ACCESS_DENIED);
    DWORD size{};
    TOKEN_ELEVATION elevation{};
    if(!GetTokenInformation(token.h,TokenElevation,&elevation,sizeof(elevation),&size)||elevation.TokenIsElevated)return fail("broker token elevation");
    BOOL in_job=FALSE;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
    constexpr DWORD required=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS|
        JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_JOB_MEMORY|JOB_OBJECT_LIMIT_PROCESS_TIME;
    if(!IsProcessInJob(GetCurrentProcess(),nullptr,&in_job)||!in_job)return fail("broker job membership");
    if(!QueryInformationJobObject(nullptr,JobObjectExtendedLimitInformation,&limit,static_cast<DWORD>(sizeof(limit)),nullptr))return fail("query broker job limits");
    if((limit.BasicLimitInformation.LimitFlags&required)!=required||limit.BasicLimitInformation.ActiveProcessLimit!=1||
        limit.ProcessMemoryLimit>192u*1024u*1024u||limit.JobMemoryLimit>192u*1024u*1024u)
        return fail("broker job limits mismatch",ERROR_INVALID_DATA);
    if(!QueryInformationJobObject(nullptr,JobObjectCpuRateControlInformation,&cpu,static_cast<DWORD>(sizeof(cpu)),nullptr))return fail("query broker CPU hard cap");
    if((cpu.ControlFlags&(JOB_OBJECT_CPU_RATE_CONTROL_ENABLE|JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP))!=
        (JOB_OBJECT_CPU_RATE_CONTROL_ENABLE|JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP)||cpu.CpuRate>1000)
        return fail("broker CPU limit mismatch",ERROR_INVALID_DATA);
    return true;
}
inline bool restricted_token(Handle& restricted){
    Handle source;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY|TOKEN_DUPLICATE|TOKEN_ASSIGN_PRIMARY|TOKEN_ADJUST_DEFAULT,&source.h))return fail("open original broker token");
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
        1,&restricting,&restricted.h))return fail("CreateRestrictedToken");
    PSID low{};
    if(!ConvertStringSidToSidW(L"S-1-16-4096",&low))return false;
    TOKEN_MANDATORY_LABEL label{{low,SE_GROUP_INTEGRITY}};
    const BOOL ok=SetTokenInformation(restricted.h,TokenIntegrityLevel,&label,
        static_cast<DWORD>(sizeof(label)+GetLengthSid(low)));
    const DWORD integrity_error=ok?ERROR_SUCCESS:GetLastError();
    LocalFree(low);
    return ok!=FALSE||fail("set low integrity",integrity_error);
}
inline bool configure_job(HANDLE job,DWORD cpu_rate=800,SIZE_T memory=192u*1024u*1024u){
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS|JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_JOB_MEMORY|
        JOB_OBJECT_LIMIT_PRIORITY_CLASS|JOB_OBJECT_LIMIT_PROCESS_TIME;
    limit.BasicLimitInformation.ActiveProcessLimit=1;
    limit.BasicLimitInformation.PriorityClass=BELOW_NORMAL_PRIORITY_CLASS;
    limit.BasicLimitInformation.PerProcessUserTimeLimit.QuadPart=30LL*10000000;
    limit.ProcessMemoryLimit=memory;limit.JobMemoryLimit=memory;
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
    cpu.ControlFlags=JOB_OBJECT_CPU_RATE_CONTROL_ENABLE|JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
    cpu.CpuRate=cpu_rate; // broker 8% + classifier 2% of total CPU
    if(!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limit,static_cast<DWORD>(sizeof(limit))))return fail("job extended limits");
    if(!SetInformationJobObject(job,JobObjectCpuRateControlInformation,&cpu,static_cast<DWORD>(sizeof(cpu))))return fail("job CPU hard cap");
    return true;
}
namespace wire=media::quick_scan_wire;
struct ClassifierPipe{
    HANDLE input{},output{};
    bool valid()const{return input&&output&&GetFileType(input)==FILE_TYPE_PIPE&&GetFileType(output)==FILE_TYPE_PIPE;}
    bool exchange(const wire::Request& request,wire::Response& response)const{
        if(!valid())return fail("classifier pipe handles",ERROR_INVALID_HANDLE);
        if(!write_all(input,QByteArray(reinterpret_cast<const char*>(&request),static_cast<qsizetype>(sizeof(request)))))return fail("classifier request write");
        auto* cursor=reinterpret_cast<char*>(&response);DWORD left=static_cast<DWORD>(sizeof(response));
        const auto started=GetTickCount64();
        while(left){
            if(GetTickCount64()-started>5000)return fail("classifier response timeout",WAIT_TIMEOUT);
            DWORD available{};
            if(!PeekNamedPipe(output,nullptr,0,nullptr,&available,nullptr))return fail("classifier response pipe");
            if(!available){Sleep(2);continue;}
            DWORD done{};
            if(!ReadFile(output,cursor,qMin(left,available),&done,nullptr)||!done)return fail("classifier response read");
            cursor+=done;left-=done;
        }
        if(response.signature!=wire::magic||response.count!=request.count)return fail("classifier response framing",ERROR_INVALID_DATA);
        return true;
    }
    bool finish()const{
        wire::Request request{};request.signature=wire::magic;
        wire::Response response{};
        return exchange(request,response);
    }
};
inline ClassifierPipe classifier_from_args(const QStringList& args){
    if(args.size()!=4)return {};
    bool first=false,second=false;
    const auto a=args[2].toULongLong(&first),b=args[3].toULongLong(&second);
    if(!first||!second||!a||!b||a==b||a>static_cast<qulonglong>(UINTPTR_MAX)||b>static_cast<qulonglong>(UINTPTR_MAX))return {};
    return {reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(a)),reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(b))};
}
inline QByteArray digest_handle(HANDLE handle){
    if(handle==INVALID_HANDLE_VALUE)return {};
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{},zero{};
    if(!GetFileInformationByHandle(handle,&info)||(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))||
        !GetFileSizeEx(handle,&size)||size.QuadPart<=0||size.QuadPart>16*1024*1024||
        !SetFilePointerEx(handle,zero,nullptr,FILE_BEGIN))return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    char buffer[65536];qint64 total=0;
    for(;;){
        DWORD n{};
        if(!ReadFile(handle,buffer,static_cast<DWORD>(sizeof(buffer)),&n,nullptr))return {};
        if(!n)break;
        total+=n;if(total>size.QuadPart)return {};
        hash.addData(QByteArrayView(buffer,static_cast<qsizetype>(n)));
    }
    return total==size.QuadPart?hash.result():QByteArray{};
}
inline bool container_token(HANDLE process,PSID sid){
    Handle token;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token.h))return fail("open classifier token");
    DWORD flag{},size{};
    if(!GetTokenInformation(token.h,TokenIsAppContainer,&flag,sizeof(flag),&size)||!flag)return fail("classifier AppContainer flag");
    alignas(TOKEN_GROUPS) std::array<std::byte,4096> data{};
    if(!GetTokenInformation(token.h,TokenAppContainerSid,data.data(),static_cast<DWORD>(data.size()),&size))return false;
    const auto actual=reinterpret_cast<const TOKEN_APPCONTAINER_INFORMATION*>(data.data())->TokenAppContainer;
    if(!actual||!EqualSid(actual,sid))return fail("classifier SID mismatch",ERROR_ACCESS_DENIED);
    if(!GetTokenInformation(token.h,TokenCapabilities,data.data(),static_cast<DWORD>(data.size()),&size)||
        reinterpret_cast<const TOKEN_GROUPS*>(data.data())->GroupCount!=0)return fail("classifier capabilities mismatch");
    DWORD count{};PSID_AND_ATTRIBUTES exceptions{};
    const HMODULE firewall=LoadLibraryExW(L"FirewallAPI.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!firewall)return fail("load FirewallAPI");
    using GetConfig=DWORD (WINAPI*)(DWORD*,PSID_AND_ATTRIBUTES*);
    const auto address=GetProcAddress(firewall,"NetworkIsolationGetAppContainerConfig");
    GetConfig get{};static_assert(sizeof(get)==sizeof(address));std::memcpy(&get,&address,sizeof(get));
    const DWORD config_status=get?get(&count,&exceptions):ERROR_PROC_NOT_FOUND;
    const bool loaded=config_status==ERROR_SUCCESS;
    bool exempt=false;
    if(loaded&&exceptions){
        for(DWORD i=0;i<count;++i){
            if(exceptions[i].Sid&&EqualSid(exceptions[i].Sid,sid))exempt=true;
            if(exceptions[i].Sid)HeapFree(GetProcessHeap(),0,exceptions[i].Sid);
        }
        HeapFree(GetProcessHeap(),0,exceptions);
    }
    FreeLibrary(firewall);
    if(!loaded)return fail("loopback exemption query",config_status);
    if(exempt)return fail("unexpected loopback exemption",ERROR_ACCESS_DENIED);
    return true;
}
inline std::wstring job_name(const QString& run_id){
    if(QUuid(run_id).isNull())return {};
    return (QStringLiteral("Local\\MediaIntelligence.QuickScan.")+run_id).toStdWString();
}
inline std::wstring classifier_job_name(const QString& run_id){
    const auto name=job_name(run_id);return name.empty()?name:name+L".Classifier";
}
struct ClassifierContainer{
    PSID sid{};
    std::wstring name;
    Handle job,process,request,reply;
    bool created{};
    static constexpr auto recovery_key="quickScan/containerPending";
    bool cleanup(){
        if(process.h&&WaitForSingleObject(process.h,0)!=WAIT_OBJECT_0){
            if(job.h)TerminateJobObject(job.h,4);
            if(WaitForSingleObject(process.h,5000)!=WAIT_OBJECT_0)return false;
        }
        if(created){
            const auto result=DeleteAppContainerProfile(name.c_str());
            if(FAILED(result)&&result!=HRESULT_FROM_WIN32(ERROR_NOT_FOUND))return fail("DeleteAppContainerProfile",static_cast<DWORD>(result));
            created=false;
            auto prefs=quick_scan_authority::preferences();
            prefs.remove(recovery_key);prefs.sync();
        }
        return true;
    }
    ~ClassifierContainer(){cleanup();if(sid)FreeSid(sid);}
    bool start(const QString& run_id){
        auto prefs=quick_scan_authority::preferences();prefs.sync();
        const auto pending=prefs.value(recovery_key).toString();
        if(!pending.isEmpty()){
            if(!QRegularExpression("^MediaIntelligence\\.QuickScan\\.[0-9a-f]{32}$").match(pending).hasMatch())return false;
            const auto old=DeleteAppContainerProfile(pending.toStdWString().c_str());
            if(FAILED(old)&&old!=HRESULT_FROM_WIN32(ERROR_NOT_FOUND))return fail("recover previous AppContainer",static_cast<DWORD>(old));
            prefs.remove(recovery_key);prefs.sync();
            if(prefs.status()!=QSettings::NoError)return false;
        }
        auto nonce=QUuid::createUuid().toString(QUuid::WithoutBraces);nonce.remove('-');
        const auto profile=QString("MediaIntelligence.QuickScan.")+nonce;
        name=profile.toStdWString();
        prefs.setValue(recovery_key,profile);prefs.sync();
        if(prefs.status()!=QSettings::NoError)return false;
        const auto result=CreateAppContainerProfile(name.c_str(),name.c_str(),L"Isolated media classification",nullptr,0,&sid);
        if(FAILED(result)){prefs.remove(recovery_key);prefs.sync();return fail("CreateAppContainerProfile",static_cast<DWORD>(result));}
        created=true;
        LPWSTR sid_text{};
        if(!ConvertSidToStringSidW(sid,&sid_text))return false;
        LPWSTR folder{};
        const auto located=GetAppContainerFolderPath(sid_text,&folder);
        LocalFree(sid_text);
        if(FAILED(located)||!folder)return fail("GetAppContainerFolderPath",static_cast<DWORD>(located));
        const std::wstring work(folder);CoTaskMemFree(folder);
        const auto staged=work+L"\\media_quick_scan_worker.exe";
        const auto source=QDir::toNativeSeparators(QCoreApplication::applicationDirPath()+"/media_quick_scan_worker.exe").toStdWString();
        Handle source_file(CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        const auto digest=digest_handle(source_file.h);
        if(digest.isEmpty())return fail("read classifier executable");
        if(!CopyFileW(source.c_str(),staged.c_str(),TRUE))return fail("stage classifier executable");
        Handle staged_file(CreateFileW(staged.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(digest_handle(staged_file.h)!=digest)return fail("verify staged classifier digest",ERROR_INVALID_DATA);
        const auto job_id=classifier_job_name(run_id);
        SetLastError(ERROR_SUCCESS);
        job.h=CreateJobObjectW(nullptr,job_id.empty()?nullptr:job_id.c_str());
        if(!job.h||(!job_id.empty()&&GetLastError()==ERROR_ALREADY_EXISTS))return fail("classifier job creation");
        if(!configure_job(job.h,200,64u*1024u*1024u))return false;
        SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
        Handle child_input,child_output;
        if(!CreatePipe(&child_input.h,&request.h,&inheritable,65536)||
            !CreatePipe(&reply.h,&child_output.h,&inheritable,65536))return fail("classifier anonymous pipes");
        SIZE_T bytes{};InitializeProcThreadAttributeList(nullptr,4,0,&bytes);
        if(!bytes)return false;
        std::vector<std::max_align_t> storage((bytes+sizeof(std::max_align_t)-1)/sizeof(std::max_align_t));
        auto* attributes=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if(!InitializeProcThreadAttributeList(attributes,4,0,&bytes))return fail("classifier process attributes");
        struct Cleanup{LPPROC_THREAD_ATTRIBUTE_LIST value;~Cleanup(){DeleteProcThreadAttributeList(value);}} guard{attributes};
        HANDLE handles[]{child_input.h,child_output.h};
        HANDLE jobs[]{job.h};
        SECURITY_CAPABILITIES capabilities{};capabilities.AppContainerSid=sid;
        DWORD64 mitigation=PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON|
            PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON;
        if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr)||
            !UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,&capabilities,sizeof(capabilities),nullptr,nullptr)||
            !UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,jobs,sizeof(jobs),nullptr,nullptr)||
            !UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY,&mitigation,sizeof(mitigation),nullptr,nullptr))return fail("configure classifier process attributes");
        STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);
        startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput=child_input.h;startup.StartupInfo.hStdOutput=child_output.h;startup.StartupInfo.hStdError=child_output.h;
        startup.lpAttributeList=attributes;
        PROCESS_INFORMATION pi{};
        wchar_t windows[MAX_PATH]{};
        const auto length=GetWindowsDirectoryW(windows,MAX_PATH);
        if(!length||length>=MAX_PATH)return fail("read Windows directory");
        // Match the isolated decoder launch environment: AppContainer creation
        // requires LOCALAPPDATA even when the caller supplies an explicit block.
        // All writable locations point into this unique profile, not the user's
        // ordinary profile; never inherit credentials, proxies or custom PATH.
        const std::wstring system_directory(windows,length);
        std::wstring environment=L"LOCALAPPDATA="+work;
        environment.push_back(L'\0');environment+=L"PATH="+system_directory+L"\\System32";
        environment.push_back(L'\0');environment+=L"SystemRoot="+system_directory;
        environment.push_back(L'\0');environment+=L"TEMP="+work;
        environment.push_back(L'\0');environment+=L"TMP="+work;
        environment.push_back(L'\0');environment+=L"WINDIR="+system_directory;
        environment.push_back(L'\0');environment.push_back(L'\0');
        auto command=L"\""+staged+L"\"";
        if(!CreateProcessW(staged.c_str(),command.data(),nullptr,nullptr,TRUE,
            CREATE_SUSPENDED|CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT|EXTENDED_STARTUPINFO_PRESENT,
            environment.data(),work.c_str(),&startup.StartupInfo,&pi))return fail("CreateProcessW AppContainer");
        process.h=pi.hProcess;Handle thread(pi.hThread);
        BOOL assigned=FALSE;
        if(!IsProcessInJob(process.h,job.h,&assigned)||!assigned)return fail("classifier job membership");
        if(!container_token(process.h,sid))return fail("classifier token verification");
        if(ResumeThread(thread.h)==static_cast<DWORD>(-1))return fail("resume classifier");
        return true;
    }
    bool completed(){
        if(!process.h||WaitForSingleObject(process.h,5000)!=WAIT_OBJECT_0)return fail("classifier completion wait");
        DWORD code{};if(!GetExitCodeProcess(process.h,&code))return fail("read classifier exit status");
        if(code!=0)return fail("classifier exited",code);
        return cleanup();
    }
};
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
    const auto run_id=probe?QString():QJsonDocument::fromJson(request).object().value("run_id").toString();
    ClassifierContainer classifier;
    if(!classifier.start(run_id)){fail("classifier startup");return 4;}
    Handle restricted;
    if(!restricted_token(restricted)){fail("restricted broker token");return 4;}
    const auto name=probe?std::wstring{}:job_name(QJsonDocument::fromJson(request).object().value("run_id").toString());
    if(!probe&&name.empty())return 2;
    SetLastError(ERROR_SUCCESS);
    Handle job(CreateJobObjectW(nullptr,name.empty()?nullptr:name.c_str()));
    if(!job.h||(!name.empty()&&GetLastError()==ERROR_ALREADY_EXISTS)){fail("broker job creation");return 4;}
    if(!configure_job(job.h))return 4;
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    Handle input_read,input_write;
    if(!CreatePipe(&input_read.h,&input_write.h,&inheritable,65536)||
        !SetHandleInformation(input_write.h,HANDLE_FLAG_INHERIT,0))return 4;
    Handle output,error;
    const auto duplicate=[&](DWORD which,Handle& target){
        return DuplicateHandle(GetCurrentProcess(),GetStdHandle(which),GetCurrentProcess(),
            &target.h,0,TRUE,DUPLICATE_SAME_ACCESS)!=FALSE;
    };
    if(!duplicate(STD_OUTPUT_HANDLE,output)||!duplicate(STD_ERROR_HANDLE,error)){fail("duplicate broker output handles");return 4;}
    SIZE_T bytes{};
    InitializeProcThreadAttributeList(nullptr,3,0,&bytes);
    if(!bytes)return 4;
    std::vector<std::max_align_t> storage((bytes+sizeof(std::max_align_t)-1)/sizeof(std::max_align_t));
    auto* attributes=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if(!InitializeProcThreadAttributeList(attributes,3,0,&bytes)){fail("broker process attributes");return 4;}
    struct Attributes{LPPROC_THREAD_ATTRIBUTE_LIST p;~Attributes(){DeleteProcThreadAttributeList(p);}} cleanup{attributes};
    HANDLE handles[]{input_read.h,output.h,error.h,classifier.request.h,classifier.reply.h};
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr)){fail("broker handle list");return 4;}
    HANDLE jobs[]{job.h};
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,jobs,sizeof(jobs),nullptr,nullptr)){fail("broker job list");return 4;}
    DWORD64 mitigation=PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON|
        PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON;
    if(!UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY,&mitigation,sizeof(mitigation),nullptr,nullptr)){fail("broker mitigation policy");return 4;}
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb=sizeof(startup);
    startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput=input_read.h;startup.StartupInfo.hStdOutput=output.h;startup.StartupInfo.hStdError=error.h;
    startup.lpAttributeList=attributes;
    PROCESS_INFORMATION process{};
    const auto executable=QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    auto command=std::wstring(L"\"")+executable+(probe?L"\" --quick-scan-probe-worker":L"\" --quick-scan-worker");
    command+=L" "+std::to_wstring(reinterpret_cast<std::uintptr_t>(classifier.request.h))+L" "+
        std::to_wstring(reinterpret_cast<std::uintptr_t>(classifier.reply.h));
    if(!CreateProcessAsUserW(restricted.h,executable.c_str(),command.data(),nullptr,nullptr,TRUE,
        CREATE_SUSPENDED|CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT|BELOW_NORMAL_PRIORITY_CLASS,
        nullptr,nullptr,&startup.StartupInfo,&process)){fail("CreateProcessAsUserW broker");return 4;}
    Handle child(process.hProcess),thread(process.hThread);
    BOOL assigned=FALSE;
    if(!IsProcessInJob(child.h,job.h,&assigned)||!assigned||!write_all(input_write.h,request)){
        fail("broker job assignment or request delivery");
        TerminateProcess(child.h,4);WaitForSingleObject(child.h,5000);return 4;
    }
    CloseHandle(input_write.h);input_write.h=nullptr;
    if(ResumeThread(thread.h)==static_cast<DWORD>(-1)){
        fail("resume broker");
        TerminateJobObject(job.h,4);WaitForSingleObject(child.h,5000);return 4;
    }
    const auto wait=WaitForSingleObject(child.h,70000);
    if(wait!=WAIT_OBJECT_0){fail("broker completion wait",wait);TerminateJobObject(job.h,4);WaitForSingleObject(child.h,5000);return 4;}
    DWORD code{};
    if(!GetExitCodeProcess(child.h,&code)){fail("read broker exit status");return 4;}
    if(code!=0)fail("broker exited",code);
    if(code>4)return 4;
    if(code==0&&!classifier.completed()){fail("classifier completion");return 4;}
    return static_cast<int>(code);
}
}
#endif
