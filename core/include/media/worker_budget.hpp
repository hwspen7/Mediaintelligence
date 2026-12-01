#pragma once
#include <memory>
namespace media {
// Process-local budget for native parallel worker threads. Admission never
// waits: nested parallel calls fail closed rather than deadlocking the pool.
class WorkerBudget {
    struct State;
    std::shared_ptr<State> state_;
public:
    class Lease {
        friend class WorkerBudget;
        std::shared_ptr<State> state_;
        unsigned count_{};
        Lease(std::shared_ptr<State> state,unsigned count) noexcept;
        void release() noexcept;
    public:
        Lease() noexcept=default;
        ~Lease();
        Lease(Lease&& other) noexcept;
        Lease& operator=(Lease&& other) noexcept;
        Lease(const Lease&)=delete;
        Lease& operator=(const Lease&)=delete;
        [[nodiscard]] unsigned count() const noexcept{return count_;}
    };
    explicit WorkerBudget(unsigned capacity);
    [[nodiscard]] Lease acquire_up_to(unsigned requested);
    [[nodiscard]] unsigned capacity() const noexcept;
    [[nodiscard]] unsigned used() const;
    [[nodiscard]] unsigned peak() const;
};
[[nodiscard]] WorkerBudget& shared_worker_budget();
}
