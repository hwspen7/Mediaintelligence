#pragma once
#include <atomic>
#include <memory>
#include <utility>

namespace media {
// A process-local fail-fast guard for all native mutation and replay entrypoints.
// It is deliberately non-reentrant. External processes are not coordinated.
class MutationGate {
    std::shared_ptr<std::atomic_bool> busy_ = std::make_shared<std::atomic_bool>(false);
public:
    class Lease {
        friend class MutationGate;
        std::shared_ptr<std::atomic_bool> busy_;
        explicit Lease(std::shared_ptr<std::atomic_bool> busy) noexcept : busy_(std::move(busy)) {}
    public:
        ~Lease();
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        Lease(Lease&&) = delete;
        Lease& operator=(Lease&&) = delete;
    };
    MutationGate() = default;
    MutationGate(const MutationGate&) = delete;
    MutationGate& operator=(const MutationGate&) = delete;
    [[nodiscard]] Lease acquire();
};
[[nodiscard]] MutationGate& shared_mutation_gate();
}
