#include "execution_runtime/platform_resources.hpp"
#include "system_security/path_policy.hpp"
#include "storage_engine/linux_storage.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <thread>
#include <array>
#include <cstddef>
#include <cstring>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#else
#include <unistd.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#endif
#endif

namespace media {
FaultKind classify_storage_error(const std::error_code& error) noexcept {
#ifdef _WIN32
    if (error.category()==std::system_category()) {
        switch (error.value()) {
            case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT: return FaultKind::permission;
            case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return FaultKind::capacity;
            case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return FaultKind::missing;
            case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS:
            case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: return FaultKind::conflict;
            case ERROR_NOT_READY: case ERROR_DEVICE_NOT_CONNECTED: return FaultKind::unavailable;
            case ERROR_CRC: case ERROR_IO_DEVICE: case ERROR_READ_FAULT:
            case ERROR_WRITE_FAULT: return FaultKind::io;
        }
    }
#endif
    if (error==std::errc::permission_denied || error==std::errc::read_only_file_system)
        return FaultKind::permission;
    if (error==std::errc::no_space_on_device || error==std::errc::file_too_large)
        return FaultKind::capacity;
    if (error==std::errc::no_such_file_or_directory) return FaultKind::missing;
    if (error==std::errc::file_exists || error==std::errc::device_or_resource_busy)
        return FaultKind::conflict;
    if (error==std::errc::no_such_device || error==std::errc::no_such_device_or_address)
        return FaultKind::unavailable;
    if (error==std::errc::io_error) return FaultKind::io;
    return FaultKind::unknown;
}
std::string_view fault_name(FaultKind k) noexcept {
    switch(k){
        case FaultKind::permission:return "permission";
        case FaultKind::capacity:return "capacity";
        case FaultKind::missing:return "missing";
        case FaultKind::conflict:return "conflict";
        case FaultKind::unavailable:return "unavailable";
        case FaultKind::io:return "io";
        case FaultKind::unknown:return "unknown";
    }
    return "unknown";
}
HardwareResources discover_hardware() {
    HardwareResources out;
    out.logical_processors=std::max(1u,std::thread::hardware_concurrency());
#ifdef _WIN32
    MEMORYSTATUSEX status{};
    status.dwLength=sizeof(status);
    if(GlobalMemoryStatusEx(&status)){
        out.total_memory=status.ullTotalPhys;
        out.available_memory=status.ullAvailPhys;
    }
#ifdef PF_AVX2_INSTRUCTIONS_AVAILABLE
    out.avx2=IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)!=FALSE;
#endif
#else
    const auto page=sysconf(_SC_PAGESIZE);
    const auto total=sysconf(_SC_PHYS_PAGES),available=sysconf(_SC_AVPHYS_PAGES);
    const auto bytes=[&](long pages)->std::uint64_t{
        if(page<=0 || pages<=0)return 0;
        const auto n=static_cast<std::uint64_t>(pages), p=static_cast<std::uint64_t>(page);
        if(n>(std::numeric_limits<std::uint64_t>::max)()/p)return 0;
        return n*p;
    };
    out.total_memory=bytes(total);
    out.available_memory=bytes(available);
#if (defined(__x86_64__) || defined(__i386__)) && (defined(__GNUC__) || defined(__clang__))
    __builtin_cpu_init();
    out.avx2=__builtin_cpu_supports("avx2")!=0;
#endif
#endif
    return out;
}
StorageResources discover_storage(const std::filesystem::path& directory) {
    const auto path=checked_absolute_path(directory);
    require_real_directory_chain(path);
    const auto info=std::filesystem::space(path);
    const auto unknown=(std::numeric_limits<std::uintmax_t>::max)();
    if(info.capacity==unknown || info.free==unknown || info.available==unknown)
        throw std::runtime_error("Storage capacity unavailable");
    return {info.capacity,info.free,info.available};
}
void require_storage_capacity(const StorageResources& resources,std::uintmax_t required,
                              std::uintmax_t reserve) {
    if(resources.available<reserve || required>resources.available-reserve)
        throw std::system_error(std::make_error_code(std::errc::no_space_on_device),
                                "Insufficient available storage");
}
unsigned recommended_workers(const HardwareResources& hw,unsigned cap,std::uint64_t bytes) {
    if(!cap || cap>64 || !bytes)throw std::invalid_argument("Invalid worker policy");
    if(!hw.available_memory)return 1;
    // Keep at least half of observed available memory out of this admission budget.
    const auto memory=std::max<std::uint64_t>(1,(hw.available_memory/2)/bytes);
    return static_cast<unsigned>(std::min<std::uint64_t>(
        std::min(cap,std::max(1u,hw.logical_processors)),memory));
}
StorageTopology discover_storage_topology(const std::filesystem::path& input){
    const auto path=checked_absolute_path(input);
    require_real_directory_chain(path);
    StorageTopology result;
#ifdef _WIN32
    struct Handle{
        HANDLE value=INVALID_HANDLE_VALUE;
        ~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    };
    wchar_t mount[MAX_PATH+1]{},name[MAX_PATH+1]{};
    if(!GetVolumePathNameW(path.c_str(),mount,static_cast<DWORD>(std::size(mount)))||
       !GetVolumeNameForVolumeMountPointW(mount,name,static_cast<DWORD>(std::size(name))))
        return result;
    std::wstring volume(name);
    if(volume.empty()||volume.back()!=L'\\')return result;
    volume.pop_back();
    Handle handle{CreateFileW(volume.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,0,nullptr)};
    if(handle.value==INVALID_HANDLE_VALUE)return result;
    constexpr std::size_t max_extents=64;
    std::array<std::byte,offsetof(VOLUME_DISK_EXTENTS,Extents)+max_extents*sizeof(DISK_EXTENT)> data{};
    DWORD returned{};
    if(!DeviceIoControl(handle.value,IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,nullptr,0,data.data(),
        static_cast<DWORD>(data.size()),&returned,nullptr))return result;
    DWORD count{};
    if(returned<offsetof(VOLUME_DISK_EXTENTS,Extents))return result;
    std::memcpy(&count,data.data(),sizeof(count));
    if(!count||count>max_extents||returned<offsetof(VOLUME_DISK_EXTENTS,Extents)+count*sizeof(DISK_EXTENT))
        return result;
    for(DWORD i=0;i<count;++i){
        DISK_EXTENT extent{};
        std::memcpy(&extent,data.data()+offsetof(VOLUME_DISK_EXTENTS,Extents)+i*sizeof(extent),sizeof(extent));
        if(std::ranges::any_of(result.disks,[&](const auto& disk){return disk.disk_number==extent.DiskNumber;}))continue;
        PhysicalStorage disk{extent.DiskNumber,StorageMedium::unknown};
        const auto device=L"\\\\.\\PhysicalDrive"+std::to_wstring(extent.DiskNumber);
        Handle physical{CreateFileW(device.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,0,nullptr)};
        if(physical.value!=INVALID_HANDLE_VALUE){
            STORAGE_PROPERTY_QUERY query{};
            query.QueryType=PropertyStandardQuery;
            query.PropertyId=StorageAdapterProperty;
            STORAGE_ADAPTER_DESCRIPTOR adapter{};
            DWORD size{};
            if(DeviceIoControl(physical.value,IOCTL_STORAGE_QUERY_PROPERTY,&query,sizeof(query),
                &adapter,sizeof(adapter),&size,nullptr)&&
                size>=offsetof(STORAGE_ADAPTER_DESCRIPTOR,BusType)+sizeof(adapter.BusType)&&
                adapter.BusType==BusTypeNvme)
                disk.medium=StorageMedium::nvme;
            else {
                query.PropertyId=StorageDeviceSeekPenaltyProperty;
                DEVICE_SEEK_PENALTY_DESCRIPTOR penalty{};
                if(DeviceIoControl(physical.value,IOCTL_STORAGE_QUERY_PROPERTY,&query,sizeof(query),
                    &penalty,sizeof(penalty),&size,nullptr)&&size>=sizeof(penalty))
                    disk.medium=penalty.IncursSeekPenalty?StorageMedium::rotating:StorageMedium::solid_state;
            }
        }
        result.disks.push_back(disk);
    }
    result.complete=!result.disks.empty()&&std::ranges::all_of(result.disks,[](const auto& disk){
        return disk.medium!=StorageMedium::unknown;
    });
#elif defined(__linux__)
    struct stat info{};
    if(lstat(path.c_str(),&info)==0&&S_ISDIR(info.st_mode))
        return discover_linux_block_topology("/sys",major(info.st_dev),minor(info.st_dev));
#else
    static_cast<void>(path);
#endif
    return result;
}
IoLimits recommended_io_limits(const HardwareResources& hw,const StorageTopology& topology,unsigned cap){
    const auto global=recommended_workers(hw,cap);
    unsigned per_volume=1;
    if(topology.complete&&!topology.disks.empty()){
        per_volume=4;
        for(const auto& disk:topology.disks){
            const auto limit=disk.medium==StorageMedium::nvme?4u:
                disk.medium==StorageMedium::solid_state?2u:1u;
            per_volume=std::min(per_volume,limit);
        }
    }
    return {global,std::min(global,per_volume)};
}

MemoryPressure MemoryPressureController::observe(const HardwareResources& hw) noexcept{
    constexpr std::uint64_t mib=1024*1024;
    const auto total=hw.total_memory,available=hw.available_memory;
    const bool critical=!total||available>total||available<64*mib||available<total/20;
    const bool constrained=available<256*mib||available<total/10;
    const auto target=critical?MemoryPressure::critical:
        constrained?MemoryPressure::constrained:MemoryPressure::normal;
    if(target>=level_){
        level_=target;recovery_samples_=0;
    }else{
        const bool recover=level_==MemoryPressure::critical?
            available>=128*mib&&available>=total/12:
            available>=512*mib&&available>=total/6;
        if(!recover)recovery_samples_=0;
        else if(++recovery_samples_>=3){
            level_=level_==MemoryPressure::critical?MemoryPressure::constrained:MemoryPressure::normal;
            recovery_samples_=0;
        }
    }
    return level_;
}

std::optional<std::uint64_t> discover_volume_identity(const std::filesystem::path& directory){
    const auto path=checked_absolute_path(directory);
    require_real_directory_chain(path);
#ifdef _WIN32
    const auto handle=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return {};
    FILE_ID_INFO id{};FILE_BASIC_INFO basic{};
    const auto safe=GetFileInformationByHandleEx(handle,FileBasicInfo,&basic,sizeof(basic))&&
        (basic.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(basic.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT);
    const auto modern=safe&&GetFileInformationByHandleEx(handle,FileIdInfo,&id,sizeof(id));
    BY_HANDLE_FILE_INFORMATION legacy{};
    // FileIdInfo is unavailable on some removable/exFAT volumes. The legacy
    // handle query still provides the real volume serial for a locked directory.
    const auto fallback=!modern&&GetFileInformationByHandle(handle,&legacy)&&
        (legacy.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(legacy.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT);
    CloseHandle(handle);
    if(modern)return id.VolumeSerialNumber;
    if(fallback)return legacy.dwVolumeSerialNumber;
#else
    struct stat info{};
    if(lstat(path.c_str(),&info)==0&&S_ISDIR(info.st_mode))return static_cast<std::uint64_t>(info.st_dev);
#endif
    return {};
}

StorageObservation observe_storage_identity(const std::filesystem::path& directory){
    const auto before=discover_volume_identity(directory);
    if(!before)throw std::runtime_error("Storage volume identity unavailable");
    auto topology=discover_storage_topology(directory);
    std::ranges::sort(topology.disks,{},&PhysicalStorage::disk_number);
    const auto after=discover_volume_identity(directory);
    if(before!=after)throw std::runtime_error("Storage volume changed during discovery");
    return {*before,std::move(topology)};
}
void require_same_storage(const StorageObservation& original,const StorageObservation& current){
    if(original.volume!=current.volume||(original.topology.complete&&original.topology!=current.topology))
        throw std::system_error(std::make_error_code(std::errc::no_such_device),"Storage identity changed");
}
void verify_storage_identity(const std::filesystem::path& directory,const StorageObservation& original){
    require_same_storage(original,observe_storage_identity(directory));
}

}
