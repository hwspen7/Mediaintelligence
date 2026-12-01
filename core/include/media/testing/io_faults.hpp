#pragma once
#include <cstddef>
#include <new>
#include <stdexcept>
#include <system_error>
namespace media::testing {
// Explicit thread-local fixtures. Production builds (BUILD_TESTING=OFF)
// compile out every injection site. No environment or command-line switches.
enum class IoFault { short_read, read_error, premature_eof, allocation_failure, short_write, write_error, migration_exit };
struct FaultPlan {
    IoFault fault;
    std::size_t trigger=1,short_count=1;
};
class ScopedIoFault {
    FaultPlan plan_;
    std::size_t visits_{};
    ScopedIoFault* previous_{};
    inline static thread_local ScopedIoFault* active_{};
public:
    explicit ScopedIoFault(FaultPlan plan):plan_(plan),previous_(active_){
        if(!plan.trigger||!plan.short_count)throw std::invalid_argument("Invalid fault fixture");
        active_=this;
    }
    ~ScopedIoFault(){active_=previous_;}
    ScopedIoFault(const ScopedIoFault&)=delete;
    ScopedIoFault& operator=(const ScopedIoFault&)=delete;
    static bool hit(IoFault point){
        return active_&&active_->plan_.fault==point&&++active_->visits_==active_->plan_.trigger;
    }
    static std::size_t short_count(){return active_?active_->plan_.short_count:1;}
    static void fail_io(){throw std::system_error(std::make_error_code(std::errc::io_error),"Injected I/O error");}
};
}
