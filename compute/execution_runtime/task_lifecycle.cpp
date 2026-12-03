#include "execution_runtime/task_lifecycle.hpp"
#include <stdexcept>

namespace media {
TaskLifecycle::TaskLifecycle(std::uint64_t total):state_{TaskPhase::pending,0,total} {}
TaskSnapshot TaskLifecycle::snapshot() const { std::lock_guard lock(mutex_);return state_; }
void TaskLifecycle::start() {
    std::lock_guard lock(mutex_);
    if(state_.phase!=TaskPhase::pending) throw std::logic_error("Task cannot start");
    state_.phase=TaskPhase::running;
}
void TaskLifecycle::pause() {
    std::lock_guard lock(mutex_);
    if(state_.phase!=TaskPhase::running) throw std::logic_error("Task cannot pause");
    state_.phase=TaskPhase::paused;
}
void TaskLifecycle::resume() {
    std::lock_guard lock(mutex_);
    if(state_.phase!=TaskPhase::paused) throw std::logic_error("Task cannot resume");
    state_.phase=TaskPhase::running;
    changed_.notify_all();
}
void TaskLifecycle::advance(std::uint64_t n) {
    std::lock_guard lock(mutex_);
    if(state_.phase!=TaskPhase::running || n>state_.total-state_.completed)
        throw std::logic_error("Invalid task progress");
    state_.completed+=n;
}
void TaskLifecycle::cancel() {
    {
        std::lock_guard lock(mutex_);
        if(state_.phase==TaskPhase::pending) state_.phase=TaskPhase::cancelled;
        else if(state_.phase==TaskPhase::running || state_.phase==TaskPhase::paused)
            state_.phase=TaskPhase::cancelling;
        else return;
    }
    changed_.notify_all();
    stop_.request_stop();
}
void TaskLifecycle::finish(bool success) {
    std::lock_guard lock(mutex_);
    if(state_.phase==TaskPhase::cancelling) {state_.phase=TaskPhase::cancelled;return;}
    if((state_.phase!=TaskPhase::running && state_.phase!=TaskPhase::paused) || (success && state_.completed!=state_.total))
        throw std::logic_error("Invalid task completion");
    state_.phase=success?TaskPhase::succeeded:TaskPhase::failed;
}
bool TaskLifecycle::checkpoint(std::stop_token group_stop){
    std::unique_lock lock(mutex_);
    if(!changed_.wait(lock,group_stop,[&]{return state_.phase!=TaskPhase::paused;}))
        return false;
    return !group_stop.stop_requested()&&!stop_.stop_requested()&&state_.phase==TaskPhase::running;
}
void TaskLifecycle::complete_unit(){
    std::lock_guard lock(mutex_);
    if(state_.phase==TaskPhase::cancelling)return;
    if((state_.phase!=TaskPhase::running&&state_.phase!=TaskPhase::paused)||
       state_.completed==state_.total)throw std::logic_error("Invalid completed unit");
    ++state_.completed;
}

}
