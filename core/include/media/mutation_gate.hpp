#pragma once
#include <atomic>

namespace media {
// A process-local fail-fast guard for all native mutation and replay entrypoints.
// It is deliberately non-reentrant. External processes are not coordinated.
class MutationGate {
    std::atomic_bool busy_{false};
public:
    class Lease {
        friend class MutationGate;
        MutationGate* gate_{};
        explicit Lease(MutationGate* gate) noexcept : gate_(gate) {}
    public:
        ~Lease();
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        Lease(Lease&&) = delete;
        Lease& operator=(Lease&&) = delete;
    };
    [[nodiscard]] Lease acquire();
};
[[nodiscard]] MutationGate& shared_mutation_gate();
}
