#pragma once
#include <cstddef>
#include <string>
#include <string_view>
namespace dashboard_scan_stream {
// Bounded metadata protocol; annual aggregates can exceed the former 256 KiB limit.
inline constexpr std::size_t max_payload=16u*1024u*1024u;
inline constexpr std::string_view snapshot_prefix="MI_SCAN_SNAPSHOT ";
inline constexpr std::string_view progress_prefix="MI_SCAN_PROGRESS ";
class Lines {
    std::string pending_;
    bool dropping_{};
public:
    void reset(){pending_.clear();dropping_=false;}
    template<class Sink> void feed(std::string_view chunk,Sink&& sink){
        for(const char ch:chunk){
            if(ch=='\n'){
                if(!dropping_){
                    if(!pending_.empty()&&pending_.back()=='\r')pending_.pop_back();
                    const std::string_view line(pending_);
                    if(line.starts_with(snapshot_prefix)){
                        const auto payload=line.substr(snapshot_prefix.size());
                        if(!payload.empty()&&payload.size()<=max_payload)sink(true,payload);
                    }else if(line.starts_with(progress_prefix)){
                        const auto payload=line.substr(progress_prefix.size());
                        if(!payload.empty()&&payload.size()<=16)sink(false,payload);
                    }
                }
                reset();continue;
            }
            if(dropping_)continue;
            if(pending_.size()>=max_payload+snapshot_prefix.size()+1){pending_.clear();dropping_=true;continue;}
            pending_.push_back(ch);
        }
    }
};
}
