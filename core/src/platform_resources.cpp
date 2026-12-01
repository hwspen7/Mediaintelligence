#include "media/platform_resources.hpp"
#include "media/path_policy.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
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
}
