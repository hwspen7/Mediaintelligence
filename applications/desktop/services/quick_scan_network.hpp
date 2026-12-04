#pragma once
#include <array>
#include <cstdint>
#include <functional>

namespace quick_scan_network {
using Ports=std::array<std::uint16_t,2>;
using Probe=std::function<bool(const Ports&)>;
// Positive controls bracket the isolated connection attempts. Listeners bind
// only to localhost and are closed on every exit path.
bool verify_loopback(const Probe& probe);
}
