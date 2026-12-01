#pragma once
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <system_error>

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
struct StorageResources {
    std::uintmax_t capacity{}, free{}, available{};
};
[[nodiscard]] StorageResources discover_storage(const std::filesystem::path& directory);
void require_storage_capacity(const StorageResources& resources, std::uintmax_t required,
                              std::uintmax_t reserve = 0);
// Conservative initial admission policy, not a live adaptive controller.
// Unknown memory results in one worker; explicit user caps are never exceeded.
[[nodiscard]] unsigned recommended_workers(const HardwareResources& hardware,
    unsigned cap = 8, std::uint64_t bytes_per_worker = 64ull*1024*1024);
}
