#include "media/mutation_gate.hpp"
#include <stdexcept>

namespace media {
MutationGate::Lease::~Lease() {
    gate_->busy_.store(false, std::memory_order_release);
}
MutationGate::Lease MutationGate::acquire() {
    bool expected = false;
    if (!busy_.compare_exchange_strong(expected, true, std::memory_order_acquire))
        throw std::runtime_error("Another file mutation is active");
    return Lease(this);
}
MutationGate& shared_mutation_gate() {
    static MutationGate gate;
    return gate;
}
}
