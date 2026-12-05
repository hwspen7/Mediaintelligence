#include "storage_engine/file_reader.hpp"
#ifdef MEDIA_ENABLE_FAULT_FIXTURES
#include "system_security/io_faults.hpp"
#endif
#include "system_security/path_policy.hpp"
#include "system_security/private_workspace.hpp"
#include "execution_runtime/resource_budget.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <system_error>
#include <vector>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <aclapi.h>
#include <sddl.h>
#include <objbase.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <openssl/evp.h>
#endif

namespace media {
namespace {
constexpr std::size_t block_size = file_read_block_bytes;
void check_stop(std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
}
#ifdef _WIN32
[[noreturn]] void os_error(const char* message) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), message);
}
void crypto_check(NTSTATUS status) {
    if (status < 0) throw std::runtime_error("SHA-256 provider failed");
}
class Digest {
    BCRYPT_ALG_HANDLE algorithm_{};
    BCRYPT_HASH_HANDLE hash_{};
    std::vector<UCHAR> storage_;
public:
    Digest() {
        crypto_check(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
        try {
            DWORD size{}, received{};
            crypto_check(BCryptGetProperty(algorithm_, BCRYPT_OBJECT_LENGTH,
                reinterpret_cast<PUCHAR>(&size), sizeof(size), &received, 0));
            storage_.resize(size);
            crypto_check(BCryptCreateHash(algorithm_, &hash_, storage_.data(), size, nullptr, 0, 0));
        } catch (...) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
            throw;
        }
    }
    ~Digest() {
        if (hash_) BCryptDestroyHash(hash_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    void update(std::span<std::byte> bytes) {
        crypto_check(BCryptHashData(hash_, reinterpret_cast<PUCHAR>(bytes.data()),
                                   static_cast<ULONG>(bytes.size()), 0));
    }
    std::array<unsigned char, 32> finish() {
        std::array<unsigned char, 32> bytes{};
        crypto_check(BCryptFinishHash(hash_, bytes.data(), static_cast<ULONG>(bytes.size()), 0));
        return bytes;
    }
};
#else
[[noreturn]] void os_error(const char* message) {
    throw std::system_error(errno, std::generic_category(), message);
}
class Digest {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx_{EVP_MD_CTX_new(), EVP_MD_CTX_free};
public:
    Digest() {
        if (!ctx_ || EVP_DigestInit_ex(ctx_.get(), EVP_sha256(), nullptr) != 1)
            throw std::runtime_error("SHA-256 initialization failed");
    }
    void update(std::span<std::byte> bytes) {
        if (EVP_DigestUpdate(ctx_.get(), bytes.data(), bytes.size()) != 1)
            throw std::runtime_error("SHA-256 update failed");
    }
    std::array<unsigned char, 32> finish() {
        std::array<unsigned char, 32> bytes{};
        unsigned int size{};
        if (EVP_DigestFinal_ex(ctx_.get(), bytes.data(), &size) != 1 || size != bytes.size())
            throw std::runtime_error("SHA-256 finalization failed");
        return bytes;
    }
};
#endif

void verify(const FileReader& reader, const FileIdentity& expected) {
    if (reader.identity() != expected) throw std::runtime_error("File changed during operation");
}
void verify_path(const std::filesystem::path& path, const FileIdentity& expected) {
    FileReader current(path);
    verify(current, expected);
}
std::size_t fill(FileReader& reader, std::span<std::byte> buffer, std::stop_token stop) {
    std::size_t total = 0;
    while (total < buffer.size()) {
        check_stop(stop);
        const auto count = reader.read(buffer.subspan(total));
        if (count == 0) break;
        total += count;
    }
    return total;
}
}

struct FileReader::State {
    ResourceBudget::Lease handles;
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    bool exfat_snapshot=false;
    std::vector<HANDLE> directories;
    ~State() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        for (auto it = directories.rbegin(); it != directories.rend(); ++it) CloseHandle(*it);
    }
    void lock_directory(const std::filesystem::path& path) {
        const auto h = CreateFileW(win32_file_path(path).c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) os_error("Open parent directory");
        try { directories.push_back(h); }
        catch (...) { CloseHandle(h); throw; }
        FILE_BASIC_INFO info{};
        if (!GetFileInformationByHandleEx(h, FileBasicInfo, &info, sizeof(info)))
            os_error("Inspect parent directory");
        if (!(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Unsafe parent directory");
    }
#else
    int handle = -1;
    int directory = -1;
    ~State() {
        if (handle >= 0) close(handle);
        if (directory >= 0) close(directory);
    }
    void open_directory_chain(const std::filesystem::path& parent) {
        directory = open(parent.root_path().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (directory < 0) os_error("Open root directory");
        for (const auto& part : parent.relative_path()) {
            const auto next = openat(directory, part.c_str(), O_RDONLY | O_DIRECTORY |
                O_NOFOLLOW | O_CLOEXEC);
            if (next < 0) os_error("Open parent directory");
            close(directory);
            directory = next;
        }
    }
#endif
};

#ifdef _WIN32
FileReader::FileReader(const std::filesystem::path& path):FileReader(path,false){}
FileReader::FileReader(const std::filesystem::path& path,bool allow_exfat_snapshot)
#else
FileReader::FileReader(const std::filesystem::path& path)
#endif
    :state_(std::make_unique<State>()) {
    const auto absolute = checked_absolute_path(path);
    if (!absolute.has_filename()) throw std::runtime_error("File path requires a filename");
    const auto relative=absolute.parent_path().relative_path();
    const auto depth=static_cast<std::size_t>(std::distance(relative.begin(),relative.end()));
    if(depth>256)throw std::runtime_error("Reader directory depth exceeds policy");
#ifdef _WIN32
    state_->handles=reader_handle_budget().acquire_now(depth+2);
    auto parent = absolute.root_path();
    state_->lock_directory(parent);
    for (const auto& part : absolute.parent_path().relative_path()) {
        parent /= part;
        state_->lock_directory(parent);
    }
    state_->handle = CreateFileW(win32_file_path(absolute).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (state_->handle == INVALID_HANDLE_VALUE) os_error("Open file");
    if (GetFileType(state_->handle) != FILE_TYPE_DISK)
        throw std::runtime_error("Not a disk file");
    // Check the actual opened volume, not only a drive-letter probe. exFAT
    // identifiers can change on rename; never admit them to stable identity APIs.
    wchar_t fs_name[32]{};
    if(!GetVolumeInformationByHandleW(state_->handle,nullptr,0,nullptr,nullptr,nullptr,fs_name,
        static_cast<DWORD>(std::size(fs_name))))os_error("Query source filesystem");
    const bool exfat=CompareStringOrdinal(fs_name,-1,L"exFAT",-1,TRUE)==CSTR_EQUAL;
    if(exfat&&!allow_exfat_snapshot)
        throw std::runtime_error("exFAT source requires read-only content observation or snapshot; stable file identity unavailable");
    state_->exfat_snapshot=exfat;
#else
    // At most two directory descriptors during traversal, plus file descriptor.
    state_->handles=reader_handle_budget().acquire_now(3);
    state_->open_directory_chain(absolute.parent_path());
    state_->handle = openat(state_->directory, absolute.filename().c_str(),
        O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (state_->handle < 0) os_error("Open file");
#endif
    static_cast<void>(identity());
}
FileReader::~FileReader() = default;
#ifdef _WIN32
std::uintptr_t FileReader::duplicate_worker_read_handle() const{
    HANDLE duplicate{};
    if(!DuplicateHandle(GetCurrentProcess(),state_->handle,GetCurrentProcess(),&duplicate,
        FILE_READ_DATA|FILE_READ_ATTRIBUTES|SYNCHRONIZE,TRUE,0))os_error("Duplicate worker source handle");
    return reinterpret_cast<std::uintptr_t>(duplicate);
}
#endif

FileIdentity FileReader::identity() const {
    FileIdentity result;
#ifdef _WIN32
    if(state_->exfat_snapshot){
        BY_HANDLE_FILE_INFORMATION legacy{};
        if(!GetFileInformationByHandle(state_->handle,&legacy))os_error("Read exFAT snapshot identity");
        if(legacy.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Not a regular non-reparse file");
        const auto object=(static_cast<std::uint64_t>(legacy.nFileIndexHigh)<<32)|legacy.nFileIndexLow;
        result.volume=legacy.dwVolumeSerialNumber;
        std::memcpy(result.object.data(),&object,sizeof(object));
        result.size=(static_cast<std::uint64_t>(legacy.nFileSizeHigh)<<32)|legacy.nFileSizeLow;
        ULARGE_INTEGER modified{};
        modified.LowPart=legacy.ftLastWriteTime.dwLowDateTime;
        modified.HighPart=legacy.ftLastWriteTime.dwHighDateTime;
        result.modified=static_cast<std::int64_t>(modified.QuadPart);
        // No fabricated ChangeTime. Only valid for the locked snapshot source.
        return result;
    }
    FILE_ID_INFO id{};
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    if (!GetFileInformationByHandleEx(state_->handle, FileIdInfo, &id, sizeof(id)))
        os_error("Read file identity (FileIdInfo)");
    if (!GetFileInformationByHandleEx(state_->handle, FileBasicInfo, &basic, sizeof(basic)))
        os_error("Read file identity (FileBasicInfo)");
    if (!GetFileInformationByHandleEx(state_->handle, FileStandardInfo, &standard, sizeof(standard)))
        os_error("Read file identity (FileStandardInfo)");
    if (standard.Directory || standard.DeletePending || (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        standard.EndOfFile.QuadPart < 0)
        throw std::runtime_error("Not a regular non-reparse file");
    result.volume = id.VolumeSerialNumber;
    std::memcpy(result.object.data(), id.FileId.Identifier, result.object.size());
    result.size = static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
    result.modified = basic.LastWriteTime.QuadPart;
    result.changed = basic.ChangeTime.QuadPart;
#else
    struct stat info{};
    if (fstat(state_->handle, &info) != 0) os_error("Read file identity");
    if (!S_ISREG(info.st_mode) || info.st_size < 0)
        throw std::runtime_error("Not a regular file");
    result.volume = static_cast<std::uint64_t>(info.st_dev);
    const auto inode = static_cast<std::uint64_t>(info.st_ino);
    std::memcpy(result.object.data(), &inode, sizeof(inode));
    result.size = static_cast<std::uint64_t>(info.st_size);
    result.modified = info.st_mtim.tv_sec;
    result.modified_fraction = info.st_mtim.tv_nsec;
    result.changed = info.st_ctim.tv_sec;
    result.changed_fraction = info.st_ctim.tv_nsec;
#endif
    return result;
}

FileMetadata FileReader::metadata() const {
    const auto before=identity();
    FileMetadata out;
#ifdef _WIN32
    if(state_->exfat_snapshot)throw std::runtime_error("Snapshot cannot authorize metadata or transactions");
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    if(!GetFileInformationByHandleEx(state_->handle,FileBasicInfo,&basic,sizeof(basic))||
       !GetFileInformationByHandleEx(state_->handle,FileStandardInfo,&standard,sizeof(standard)))
        os_error("Read metadata");
    out.attributes_or_mode=basic.FileAttributes;
    out.links=standard.NumberOfLinks;
    out.created=basic.CreationTime.QuadPart;
    struct Local{
        void* value{};
        ~Local(){if(value)LocalFree(value);}
    };
    PSECURITY_DESCRIPTOR security{};
    constexpr SECURITY_INFORMATION fields=OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION;
    const auto status=GetSecurityInfo(state_->handle,SE_FILE_OBJECT,fields,nullptr,nullptr,nullptr,nullptr,&security);
    Local descriptor{security};
    if(status!=ERROR_SUCCESS){SetLastError(status);os_error("Read file access policy");}
    LPWSTR sddl{};
    if(!ConvertSecurityDescriptorToStringSecurityDescriptorW(security,SDDL_REVISION_1,fields,&sddl,nullptr))
        os_error("Canonicalize file access policy");
    Local text{sddl};
    std::wstring policy(sddl);
    out.access_policy_digest=sha256_bytes(std::as_writable_bytes(std::span(policy)));
    // Query stream descriptors from the already opened file, not a fresh path.
    std::vector<std::byte> data(4096);
    while(!GetFileInformationByHandleEx(state_->handle,FileStreamInfo,data.data(),static_cast<DWORD>(data.size()))){
        if(GetLastError()!=ERROR_MORE_DATA && GetLastError()!=ERROR_INSUFFICIENT_BUFFER)
            os_error("Read file stream inventory");
        if(data.size()>=1024*1024)throw std::runtime_error("Stream inventory exceeds policy");
        data.resize(data.size()*2);
    }
    constexpr auto header=offsetof(FILE_STREAM_INFO,StreamName);
    std::size_t offset{};
    bool primary=false;
    for(;;){
        if(data.size()-offset<header)throw std::runtime_error("Invalid stream descriptor");
        FILE_STREAM_INFO entry{};
        std::memcpy(&entry,data.data()+offset,header);
        const auto length=static_cast<std::size_t>(entry.StreamNameLength);
        if(!length||length%sizeof(wchar_t)||length>data.size()-offset-header||entry.StreamSize.QuadPart<0)
            throw std::runtime_error("Invalid stream name or size");
        std::wstring name(length/sizeof(wchar_t),L'\0');
        std::memcpy(name.data(),data.data()+offset+header,length);
        if(name==L"::$DATA"){
            if(primary||static_cast<std::uint64_t>(entry.StreamSize.QuadPart)!=before.size)
                throw std::runtime_error("Primary stream size mismatch");
            primary=true;
        }else{
            if(out.auxiliary.size()>=4096)throw std::runtime_error("Too many named streams");
            const auto utf=std::filesystem::path(name).u8string();
            out.auxiliary.push_back({std::string(reinterpret_cast<const char*>(utf.data()),utf.size()),
                static_cast<std::uint64_t>(entry.StreamSize.QuadPart),{}});
        }
        if(!entry.NextEntryOffset)break;
        const auto next=static_cast<std::size_t>(entry.NextEntryOffset);
        if(next<header+length||next>data.size()-offset)throw std::runtime_error("Invalid stream offset");
        offset+=next;
    }
    if(!primary)throw std::runtime_error("Primary stream missing");
#else
    struct stat info{};
    if(fstat(state_->handle,&info)!=0)os_error("Read metadata");
    out.attributes_or_mode=static_cast<std::uint32_t>(info.st_mode);
    out.links=static_cast<std::uint64_t>(info.st_nlink);
    auto policy=std::to_string(info.st_uid)+":"+std::to_string(info.st_gid)+":"+std::to_string(info.st_mode);
    out.access_policy_digest=sha256_bytes(std::as_writable_bytes(std::span(policy)));
    const auto length=flistxattr(state_->handle,nullptr,0);
    if(length<0)os_error("List extended attributes");
    if(length>65536)throw std::runtime_error("Extended attribute names exceed policy");
    std::vector<char> names(static_cast<std::size_t>(length));
    if(length && flistxattr(state_->handle,names.data(),names.size())!=length)
        throw std::runtime_error("Extended attribute list changed");
    std::size_t offset{},total{};
    while(offset<names.size()){
        const auto begin=names.begin()+static_cast<std::ptrdiff_t>(offset);
        const auto end=std::find(begin,names.end(),'\0');
        if(end==names.end()||end==begin||out.auxiliary.size()>=4096)
            throw std::runtime_error("Invalid extended attribute list");
        std::string name(begin,end);
        offset+=name.size()+1;
        const auto bytes=fgetxattr(state_->handle,name.c_str(),nullptr,0);
        if(bytes<0)os_error("Read extended attribute size");
        const auto count=static_cast<std::size_t>(bytes);
        if(count>65536||count>1024*1024-total)throw std::runtime_error("Extended attribute budget exceeded");
        std::vector<std::byte> value(count);
        if(fgetxattr(state_->handle,name.c_str(),value.data(),value.size())!=bytes)
            throw std::runtime_error("Extended attribute changed");
        total+=count;
        out.auxiliary.push_back({std::move(name),count,sha256_bytes(value)});
    }
#endif
    std::ranges::sort(out.auxiliary,{},&MetadataItem::name);
    for(std::size_t i=1;i<out.auxiliary.size();++i)
        if(out.auxiliary[i-1].name==out.auxiliary[i].name)throw std::runtime_error("Repeated metadata name");
    verify(*this,before);
    return out;
}

std::size_t FileReader::read(std::span<std::byte> buffer) {
    if (buffer.empty()) return 0;
    auto count = std::min(buffer.size(), block_size);
#ifdef MEDIA_ENABLE_FAULT_FIXTURES
    using testing::IoFault;
    using testing::ScopedIoFault;
    if(ScopedIoFault::hit(IoFault::read_error))ScopedIoFault::fail_io();
    if(ScopedIoFault::hit(IoFault::premature_eof))return 0;
    if(ScopedIoFault::hit(IoFault::short_read))count=std::min(count,ScopedIoFault::short_count());
#endif
#ifdef _WIN32
    DWORD actual{};
    if (!ReadFile(state_->handle, buffer.data(), static_cast<DWORD>(count), &actual, nullptr))
        os_error("Read file");
    return actual;
#else
    ssize_t actual;
    do { actual = ::read(state_->handle, buffer.data(), count); } while (actual < 0 && errno == EINTR);
    if (actual < 0) os_error("Read file");
    return static_cast<std::size_t>(actual);
#endif
}

#ifdef _WIN32
bool ReadOnlyMediaSnapshot::is_exfat(const std::filesystem::path& input){
    const auto path=checked_absolute_path(input);
    auto root=path.root_path();root.make_preferred();
    wchar_t filesystem[32]{};
    if(!GetVolumeInformationW(root.c_str(),nullptr,0,nullptr,nullptr,nullptr,
        filesystem,static_cast<DWORD>(std::size(filesystem))))os_error("Query media source filesystem");
    return CompareStringOrdinal(filesystem,-1,L"exFAT",-1,TRUE)==CSTR_EQUAL;
}

ReadOnlyMediaSnapshot::ContentEvidence ReadOnlyMediaSnapshot::hash_source(const std::filesystem::path& source,std::stop_token stop){
    check_stop(stop);
    FileReader reader(source,true);
    const auto initial=reader.identity();
    Digest digest;
    std::vector<std::byte> buffer(block_size);
    std::uint64_t total=0;
    while(const auto count=fill(reader,buffer,stop)){
        if(count>initial.size-total)throw std::runtime_error("Read-only source grew");
        digest.update(std::span(buffer).first(count));
        total+=count;
    }
    check_stop(stop);
    if(total!=initial.size||reader.identity()!=initial)
        throw std::runtime_error("Read-only source changed");
    // Reopen the same path while its original handle and parents remain locked.
    FileReader reopened(source,true);
    if(reopened.identity()!=initial)throw std::runtime_error("Read-only source path changed");
    const auto bytes=digest.finish();
    constexpr char hex[]="0123456789abcdef";
    std::string sha;sha.reserve(64);
    for(const auto byte:bytes){sha.push_back(hex[byte>>4]);sha.push_back(hex[byte&15]);}
    return {total,std::move(sha)};
}

ReadOnlyMediaSnapshot::ReadOnlyMediaSnapshot(const std::filesystem::path& source,const std::filesystem::path& workspace){
    try{
        const auto layout=open_workspace_layout(workspace);
        source_.reset(new FileReader(source,true));
        const auto initial=source_->identity();
        constexpr std::uint64_t limit=8ull*1024*1024*1024;
        if(initial.size>limit)throw std::runtime_error("Media exceeds the 8 GiB snapshot budget");
        const auto capacity=std::filesystem::space(layout.temporary);
        if(capacity.available<initial.size||capacity.available-initial.size<64ull*1024*1024)
            throw std::runtime_error("Insufficient private workspace space for media snapshot");
        GUID id{};
        if(FAILED(CoCreateGuid(&id)))throw std::runtime_error("Create snapshot identifier");
        wchar_t name[40]{};
        if(!StringFromGUID2(id,name,static_cast<int>(std::size(name))))throw std::runtime_error("Format snapshot identifier");
        directory_=layout.temporary/(std::wstring(L"media-snapshot-")+name);
        static_cast<void>(create_private_workspace(directory_));
        owns_directory_=true;
        file_=directory_/checked_absolute_path(source).filename();
        Digest digest;
        {
            struct Output{
                HANDLE value=INVALID_HANDLE_VALUE;
                ~Output(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
            } output;
            output.value=CreateFileW(win32_file_path(file_).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
            if(output.value==INVALID_HANDLE_VALUE)os_error("Create private media snapshot");
            owns_file_=true;
            std::vector<std::byte> buffer(block_size);
            std::uint64_t total=0;
            while(const auto count=fill(*source_,buffer,{})){
                if(count>initial.size-total)throw std::runtime_error("Snapshot source grew");
                DWORD written{};
                if(!WriteFile(output.value,buffer.data(),static_cast<DWORD>(count),&written,nullptr))os_error("Write media snapshot");
                if(written!=count)throw std::runtime_error("Incomplete snapshot write");
                digest.update(std::span(buffer).first(count));
                total+=count;
            }
            if(total!=initial.size||source_->identity()!=initial)throw std::runtime_error("Snapshot source changed");
            if(!FlushFileBuffers(output.value))os_error("Flush media snapshot");
        }
        staged_=std::make_unique<FileReader>(file_);
        const auto raw=digest.finish();
        constexpr char hex[]="0123456789abcdef";
        std::string expected;
        for(const auto byte:raw){expected.push_back(hex[byte>>4]);expected.push_back(hex[byte&15]);}
        const auto staged=fingerprint(file_);
        if(staged.identity.size!=initial.size||staged.sha256!=expected||source_->identity()!=initial)
            throw std::runtime_error("Media snapshot verification failed");
    }catch(...){cleanup();throw;}
}

void ReadOnlyMediaSnapshot::cleanup() noexcept{
    staged_.reset();
    try{
        if(owns_file_)static_cast<void>(DeleteFileW(win32_file_path(file_).c_str()));
        if(owns_directory_)static_cast<void>(RemoveDirectoryW(win32_file_path(directory_).c_str()));
    }catch(...){}
}
ReadOnlyMediaSnapshot::~ReadOnlyMediaSnapshot(){cleanup();}
#endif

std::string sha256_bytes(std::span<std::byte> bytes) {
    Digest digest;
    while (!bytes.empty()) {
        const auto n=std::min(bytes.size(),block_size);
        digest.update(bytes.first(n));
        bytes=bytes.subspan(n);
    }
    const auto raw=digest.finish();
    constexpr char hex[]="0123456789abcdef";
    std::string out;
    out.reserve(64);
    for(const auto byte:raw){
        out.push_back(hex[byte>>4]);
        out.push_back(hex[byte&15]);
    }
    return out;
}

Fingerprint fingerprint(const std::filesystem::path& path, std::stop_token stop) {
    check_stop(stop);
    FileReader reader(path);
    const auto initial = reader.identity();
    Digest digest;
#ifdef MEDIA_ENABLE_FAULT_FIXTURES
    if(testing::ScopedIoFault::hit(testing::IoFault::allocation_failure))throw std::bad_alloc{};
#endif
    std::vector<std::byte> buffer(block_size);
    std::uint64_t total = 0;
    while (const auto count = fill(reader, buffer, stop)) {
        if (count > initial.size - total) throw std::runtime_error("File grew during hashing");
        digest.update(std::span(buffer).first(count));
        total += count;
    }
    check_stop(stop);
    verify(reader, initial);
    if (total != initial.size) throw std::runtime_error("File size changed during hashing");
    verify_path(path, initial);
    const auto bytes = digest.finish();
    constexpr char hex[] = "0123456789abcdef";
    std::string output;
    output.reserve(64);
    for (const auto byte : bytes) {
        output.push_back(hex[byte >> 4]);
        output.push_back(hex[byte & 15]);
    }
    return {initial, std::move(output)};
}

bool equal_contents(const std::filesystem::path& first, const FileIdentity& first_identity,
                    const std::filesystem::path& second, const FileIdentity& second_identity,
                    std::stop_token stop) {
    check_stop(stop);
    FileReader a(first), b(second);
    verify(a, first_identity);
    verify(b, second_identity);
    if (first_identity.size != second_identity.size) return false;
    std::vector<std::byte> left(block_size), right(block_size);
    std::uint64_t total = 0;
    bool equal = true;
    for (;;) {
        const auto n = fill(a, left, stop);
        const auto m = fill(b, right, stop);
        if (n != m || std::memcmp(left.data(), right.data(), n) != 0) {
            equal = false;
            break;
        }
        if (n > first_identity.size - total) throw std::runtime_error("File grew during comparison");
        total += n;
        if (n == 0) break;
    }
    check_stop(stop);
    verify(a, first_identity);
    verify(b, second_identity);
    verify_path(first, first_identity);
    verify_path(second, second_identity);
    if (equal && total != first_identity.size) throw std::runtime_error("File size changed during comparison");
    return equal;
}
}
