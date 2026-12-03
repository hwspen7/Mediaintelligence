#include "system_security/mutation_gate.hpp"
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace media {
MutationGate::Lease::~Lease() {
    busy_->store(false, std::memory_order_release);
}
MutationGate::Lease MutationGate::acquire() {
    bool expected = false;
    if (!busy_->compare_exchange_strong(expected, true, std::memory_order_acquire))
        throw std::runtime_error("Another file mutation is active");
    return Lease(busy_);
}
MutationGate& shared_mutation_gate() {
    static MutationGate gate;
    return gate;
}
NativeMutationGuard::NativeMutationGuard() : local_(shared_mutation_gate().acquire()) {
#ifdef _WIN32
    const auto handle = CreateMutexW(nullptr, FALSE,
        L"Global\\MediaIntelligence.NativeMutation.613bcb80-2e5b-4fb2-90c7-16bbfb45be16");
    if (!handle)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Open native mutation mutex");
    const auto result = WaitForSingleObject(handle, 0);
    if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED) {
        const auto error = GetLastError();
        CloseHandle(handle);
        if (result == WAIT_TIMEOUT) throw std::runtime_error("Another process is mutating files");
        throw std::system_error(static_cast<int>(error), std::system_category(),
                                "Acquire native mutation mutex");
    }
    handle_ = handle;
#endif
}
NativeMutationGuard::~NativeMutationGuard() {
#ifdef _WIN32
    if (handle_) {
        // Ownership cannot be transferred to another thread.
        if (!ReleaseMutex(static_cast<HANDLE>(handle_))) std::terminate();
        CloseHandle(static_cast<HANDLE>(handle_));
    }
#endif
}

}
