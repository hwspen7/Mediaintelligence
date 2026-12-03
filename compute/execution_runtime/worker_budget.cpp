#include "execution_runtime/worker_budget.hpp"
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <utility>
namespace media {
struct WorkerBudget::State {
    explicit State(unsigned n):capacity(n){}
    const unsigned capacity;
    std::mutex lock;
    unsigned used{},peak{};
};
WorkerBudget::Lease::Lease(std::shared_ptr<State> state,unsigned count) noexcept
    :state_(std::move(state)),count_(count){}
WorkerBudget::Lease::~Lease(){release();}
WorkerBudget::Lease::Lease(Lease&& other) noexcept
    :state_(std::move(other.state_)),count_(std::exchange(other.count_,0)){}
WorkerBudget::Lease& WorkerBudget::Lease::operator=(Lease&& other) noexcept{
    if(this!=&other){release();state_=std::move(other.state_);count_=std::exchange(other.count_,0);}
    return *this;
}
void WorkerBudget::Lease::release() noexcept{
    if(!count_)return;
    {std::lock_guard guard(state_->lock);state_->used-=count_;}
    count_=0;state_.reset();
}
WorkerBudget::WorkerBudget(unsigned capacity):state_(std::make_shared<State>(capacity)){
    if(!capacity||capacity>256)throw std::invalid_argument("Invalid worker capacity");
}
WorkerBudget::Lease WorkerBudget::acquire_up_to(unsigned requested){
    if(!requested)throw std::invalid_argument("Invalid worker request");
    std::lock_guard guard(state_->lock);
    const auto grant=std::min(requested,state_->capacity-state_->used);
    if(!grant)throw std::runtime_error("Native worker budget exhausted");
    state_->used+=grant;state_->peak=std::max(state_->peak,state_->used);
    return Lease(state_,grant);
}
unsigned WorkerBudget::capacity() const noexcept{return state_->capacity;}
unsigned WorkerBudget::used() const{std::lock_guard guard(state_->lock);return state_->used;}
unsigned WorkerBudget::peak() const{std::lock_guard guard(state_->lock);return state_->peak;}
WorkerBudget& shared_worker_budget(){static WorkerBudget budget(64);return budget;}
}
