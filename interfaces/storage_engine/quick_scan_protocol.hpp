#pragma once
#include <array>
#include <cstdint>
#include <type_traits>

namespace media::quick_scan_wire {
// Only suffixes, never paths or file contents, cross the trust boundary.
inline constexpr std::uint32_t magic=0x4d495153u;
inline constexpr std::uint32_t batch_limit=256;
inline constexpr std::uint32_t extension_limit=32;
struct Request {
    std::uint32_t signature{},count{};
    std::array<std::array<char,extension_limit>,batch_limit> extensions{};
};
struct Response {
    std::uint32_t signature{},count{};
    std::array<std::uint8_t,batch_limit> family{};
};
static_assert(std::is_trivially_copyable_v<Request>&&std::is_trivially_copyable_v<Response>);
}
