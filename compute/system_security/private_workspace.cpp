#include "system_security/private_workspace.hpp"
#include "system_security/path_policy.hpp"
#include <stdexcept>
#include <system_error>
#include <vector>
#include <cstring>
#include <array>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#else
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace media {
#ifdef _WIN32
namespace {
struct Handle {
    HANDLE value{};
    ~Handle(){if(value && value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
};
struct LocalMemory {
    void* value{};
    ~LocalMemory(){if(value)LocalFree(value);}
};
[[noreturn]] void fail(const char* message,DWORD code=GetLastError()){
    throw std::system_error(static_cast<int>(code),std::system_category(),message);
}
}
#endif
static std::filesystem::path private_workspace(const std::filesystem::path& input,bool create){
    const auto path=checked_absolute_path(input);
    if(!path.has_filename())throw std::invalid_argument("Workspace requires a directory name");
    require_real_directory_chain(path.parent_path());
#ifdef _WIN32
    if(GetDriveTypeW(path.root_path().c_str())!=DRIVE_FIXED)
        throw std::runtime_error("Workspace requires a fixed local volume");
    wchar_t filesystem[32]{};
    if(!GetVolumeInformationW(path.root_path().c_str(),nullptr,0,nullptr,nullptr,nullptr,
        filesystem,static_cast<DWORD>(std::size(filesystem))))fail("Query workspace volume");
    if(CompareStringOrdinal(filesystem,-1,L"NTFS",-1,TRUE)!=CSTR_EQUAL)
        throw std::runtime_error("Workspace requires NTFS");
    Handle token;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token.value))fail("Open user token");
    DWORD length{};
    if(GetTokenInformation(token.value,TokenUser,nullptr,0,&length) ||
        GetLastError()!=ERROR_INSUFFICIENT_BUFFER || !length)fail("Query user token size");
    std::vector<std::byte> data(length);
    if(!GetTokenInformation(token.value,TokenUser,data.data(),length,&length))fail("Read user token");
    const auto* user=reinterpret_cast<const TOKEN_USER*>(data.data());
    LPWSTR sid{};
    if(!ConvertSidToStringSidW(user->User.Sid,&sid))fail("Format user SID");
    LocalMemory sid_memory{sid};
    const std::wstring sddl=std::wstring(L"O:")+sid+L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;"+sid+L")";
    PSECURITY_DESCRIPTOR descriptor{};
    if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,
        &descriptor,nullptr))fail("Create private ACL");
    LocalMemory descriptor_memory{descriptor};
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES),descriptor,FALSE};
    if(create && !CreateDirectoryW(win32_file_path(path).c_str(),&attributes))fail("Create exclusive workspace");
    Handle directory{CreateFileW(win32_file_path(path).c_str(),READ_CONTROL | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
    if(directory.value==INVALID_HANDLE_VALUE)fail("Open created workspace");
    FILE_BASIC_INFO basic{};
    if(!GetFileInformationByHandleEx(directory.value,FileBasicInfo,&basic,sizeof(basic)))
        fail("Inspect created workspace");
    if(!(basic.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(basic.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Unsafe created workspace");
    PSECURITY_DESCRIPTOR actual{};
    PACL acl{};
    PSID owner{};
    const auto status=GetSecurityInfo(directory.value,SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
        &owner,nullptr,&acl,nullptr,&actual);
    if(status!=ERROR_SUCCESS)fail("Inspect workspace ACL",status);
    LocalMemory actual_memory{actual};
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision{};
    PACL expected{};
    BOOL present{},defaulted{};
    if(!GetSecurityDescriptorDacl(descriptor,&present,&expected,&defaulted)||
       !present||!expected||!owner||!EqualSid(owner,user->User.Sid)||
       !acl||!GetSecurityDescriptorControl(actual,&control,&revision)||
       !(control&SE_DACL_PROTECTED)||acl->AclRevision!=expected->AclRevision||
       acl->AceCount!=expected->AceCount)
        throw std::runtime_error("Workspace ACL did not match expected policy");
    for(DWORD i=0;i<acl->AceCount;++i){
        void* actual_ace{};void* expected_ace{};
        if(!GetAce(acl,i,&actual_ace)||!GetAce(expected,i,&expected_ace))fail("Inspect workspace ACE");
        const auto* a=static_cast<const ACE_HEADER*>(actual_ace);
        const auto* b=static_cast<const ACE_HEADER*>(expected_ace);
        if(a->AceSize!=b->AceSize||std::memcmp(a,b,a->AceSize)!=0)
            throw std::runtime_error("Workspace ACE did not match expected policy");
    }
#else
    if(create && mkdir(path.c_str(),0700)!=0)
        throw std::system_error(errno,std::generic_category(),"Create exclusive workspace");
    struct stat info{};
    if(lstat(path.c_str(),&info)!=0)
        throw std::system_error(errno,std::generic_category(),"Inspect created workspace");
    if(!S_ISDIR(info.st_mode)||info.st_uid!=geteuid()||(info.st_mode&07777)!=0700)
        throw std::runtime_error("Workspace permissions did not match expected policy");
#endif
    return path;
}
std::filesystem::path create_private_workspace(const std::filesystem::path& directory){
    return private_workspace(directory,true);
}
void verify_private_workspace(const std::filesystem::path& directory){
    static_cast<void>(private_workspace(directory,false));
}
namespace {
WorkspaceLayout layout(const std::filesystem::path& input,bool create){
    const auto root=private_workspace(input,create);
    WorkspaceLayout result{root,root/"cache",root/"models",root/"receipts",root/"diagnostics",root/"temporary"};
    for(const auto* path:{&result.cache,&result.models,&result.receipts,&result.diagnostics,&result.temporary})
        static_cast<void>(private_workspace(*path,create));
    return result;
}
}
WorkspaceLayout create_workspace_layout(const std::filesystem::path& root){return layout(root,true);}
WorkspaceLayout open_workspace_layout(const std::filesystem::path& root){return layout(root,false);}

}
