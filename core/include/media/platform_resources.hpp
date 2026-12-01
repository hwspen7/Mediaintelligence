#pragma once
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>
#include <optional>

namespace media {
enum class FaultKind { permission, capacity, missing, conflict, unavailable, io, unknown };
[[nodiscard]] FaultKind classify_storage_error(const std::error_code& error) noexcept;
[[nodiscard]] std::string_view fault_name(FaultKind kind) noexcept;
struct HardwareResources {
    unsigned logical_processors{};
    std::uint64_t total_memory{}, available_memory{};
    bool avx2{};
};
[[nodiscard]] HardwareResources discover_hardware();
enum class MemoryPressure { normal, constrained, critical };
class MemoryPressureController {
    MemoryPressure level_=MemoryPressure::normal;
    unsigned recovery_samples_{};
public:
    [[nodiscard]] MemoryPressure observe(const HardwareResources& hardware) noexcept;
    [[nodiscard]] MemoryPressure level() const noexcept{return level_;}
};
struct StorageResources {
    std::uintmax_t capacity{}, free{}, available{};
};
[[nodiscard]] StorageResources discover_storage(const std::filesystem::path& directory);
enum class StorageMedium { unknown, rotating, solid_state, nvme };
struct PhysicalStorage {
    std::uint32_t disk_number{};
    StorageMedium medium{};
    bool operator==(const PhysicalStorage&) const = default;
};
struct StorageTopology {
    bool complete{};
    std::vector<PhysicalStorage> disks;
    bool operator==(const StorageTopology&) const = default;
};
// Best-effort read-only Windows volume extent and device property query.
// Unknown/unsupported/permission-denied devices remain unknown.
[[nodiscard]] std::optional<std::uint64_t> discover_volume_identity(const std::filesystem::path& directory);
[[nodiscard]] StorageTopology discover_storage_topology(const std::filesystem::path& directory);
struct StorageObservation {
    std::uint64_t volume{};
    StorageTopology topology;
};
// Observations are not a device lock. Known physical mappings must remain
// known and identical; unknown mappings only guarantee observed volume ID.
[[nodiscard]] StorageObservation observe_storage_identity(const std::filesystem::path& directory);
void require_same_storage(const StorageObservation& original,const StorageObservation& current);
void verify_storage_identity(const std::filesystem::path& directory,const StorageObservation& original);
struct IoLimits { unsigned global{},per_volume{}; };
[[nodiscard]] IoLimits recommended_io_limits(const HardwareResources& hardware,
    const StorageTopology& topology,unsigned cap=8);
void require_storage_capacity(const StorageResources& resources, std::uintmax_t required,
                              std::uintmax_t reserve = 0);
// Conservative initial admission policy, not a live adaptive controller.
// Unknown memory results in one worker; explicit user caps are never exceeded.
[[nodiscard]] unsigned recommended_workers(const HardwareResources& hardware,
    unsigned cap = 8, std::uint64_t bytes_per_worker = 64ull*1024*1024);
}
