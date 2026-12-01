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

// All native Windows writers must hold this guard. The process-local gate
// prevents recursive acquisition; the named kernel mutex coordinates cooperating
// application processes across sessions. Hold and release on the same thread.
// A released/abandoned mutex does not imply any prior transaction completed.
class NativeMutationGuard {
    MutationGate::Lease local_;
#ifdef _WIN32
    void* handle_{};
#endif
public:
    NativeMutationGuard();
    ~NativeMutationGuard();
    NativeMutationGuard(const NativeMutationGuard&) = delete;
    NativeMutationGuard& operator=(const NativeMutationGuard&) = delete;
    NativeMutationGuard(NativeMutationGuard&&) = delete;
    NativeMutationGuard& operator=(NativeMutationGuard&&) = delete;
};
}
