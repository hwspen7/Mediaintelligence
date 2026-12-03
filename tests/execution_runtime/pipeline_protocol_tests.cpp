#include "execution_runtime/bounded_queue.hpp"
#include "execution_runtime/binary_protocol.hpp"
#include <atomic>
#include <chrono>
#include <thread>
#include <iostream>
#include <stdexcept>
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F>void reject(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,"Invalid input accepted");}
}
int main(){
    try{
        media::BoundedQueue<unsigned> queue(3);
        std::atomic_bool ok{true};
        std::jthread producer([&](std::stop_token token){
            try{for(unsigned i=0;i<10000;++i)if(!queue.push(i,token)){ok=false;break;}}
            catch(...){ok=false;}
            queue.close();
        });
        unsigned received{};
        while(auto value=queue.pop()){require(*value==received,"FIFO order");++received;}
        producer.join();
        require(ok&&received==10000&&queue.peak()<=3&&!queue.push(1),"Queue bound or close");
        media::BoundedQueue<int> blocked(1);
        require(blocked.push(1),"Initial push");
        std::atomic_bool stopped{};
        std::jthread waiting([&](std::stop_token token){
            try{static_cast<void>(blocked.push(2,token));}catch(const media::Cancelled&){stopped=true;}
        });
        waiting.request_stop();waiting.join();
        require(stopped&&blocked.pop()==1,"Cancelled push published item");
        blocked.close();require(!blocked.pop(),"Closed queue not drained");
        media::BoundedQueue<int> weighted(10,8);
        require(weighted.push(1,{},6),"Weighted admission failed");
        std::jthread weighted_waiter([&](std::stop_token token){
            try{static_cast<void>(weighted.push(2,token,3));}catch(const media::Cancelled&){}
        });
        weighted_waiter.request_stop();weighted_waiter.join();
        require(weighted.peak_bytes()==6&&weighted.pop()==1,"Weighted cancellation leaked");
        reject([&]{static_cast<void>(weighted.push(2,{},9));});
        require(weighted.push(3,{},8)&&weighted.peak_bytes()==8,"Weighted capacity not reusable");
        weighted.close();require(weighted.pop()==3&&!weighted.pop(),"Weighted drain failed");
        const std::string_view known="123456789";
        require(media::frame_crc(std::as_bytes(std::span(known)))==0xe3069283u,"CRC32C vector");
        std::array<std::byte,32> frame{};
        media::wire_write(frame,16,4);media::wire_write(frame,20,5);
        media::seal_frame(frame,media::rgb_frame_kind,8);
        const auto payload=media::open_frame(frame,media::rgb_frame_kind);
        require(payload.size()==8&&media::wire_read(payload,4)==5,"Frame roundtrip");
        for(std::size_t i=0;i<24;++i){
            auto corrupt=frame;corrupt[i]^=std::byte{1};
            reject([&]{static_cast<void>(media::open_frame(corrupt,media::rgb_frame_kind));});
        }
        for(std::size_t i=0;i<24;++i)
            reject([&]{static_cast<void>(media::open_frame(std::span(frame).first(i),media::rgb_frame_kind));});
        std::array<std::byte,48> request{};
        media::wire_write(request,16,1234);
        media::seal_frame(request,media::bmp_request_kind,32);
        require(media::open_frame(request,media::bmp_request_kind).size()==32,"Request framing failed");
        reject([&]{static_cast<void>(media::open_frame(request,media::rgb_frame_kind));});
        request[16]^=std::byte{1};
        reject([&]{static_cast<void>(media::open_frame(request,media::bmp_request_kind));});
        std::cout<<"Bounded pipeline and binary frame validation passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
