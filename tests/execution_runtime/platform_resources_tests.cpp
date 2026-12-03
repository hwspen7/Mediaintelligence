#include "execution_runtime/platform_resources.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
}
int main(){
    try{
        using media::FaultKind;
        require(media::classify_storage_error(std::make_error_code(std::errc::no_space_on_device))==FaultKind::capacity,"Capacity classification");
        require(media::classify_storage_error(std::make_error_code(std::errc::permission_denied))==FaultKind::permission,"Permission classification");
        require(media::classify_storage_error(std::make_error_code(std::errc::io_error))==FaultKind::io,"I/O classification");
        require(media::classify_storage_error(std::make_error_code(std::errc::no_such_device))==FaultKind::unavailable,"Device classification");
        const media::StorageResources fixture{100,70,60};
        media::require_storage_capacity(fixture,50,10);
        bool rejected=false;
        try{media::require_storage_capacity(fixture,51,10);}
        catch(const std::system_error& e){rejected=media::classify_storage_error(e.code())==FaultKind::capacity;}
        require(rejected,"Capacity overrun accepted");
        rejected=false;
        try{media::require_storage_capacity(fixture,(std::numeric_limits<std::uintmax_t>::max)(),10);}
        catch(const std::system_error&){rejected=true;}
        require(rejected,"Capacity arithmetic overflow");
        require(media::recommended_workers({64,1000,512,false},8,64)==4,"Memory-aware admission");
        require(media::recommended_workers({2,1000,1000,false},8,1)==2,"CPU-aware admission");
        require(media::recommended_workers({64,0,0,false})==1,"Unknown memory policy");
        const media::HardwareResources ample{16,16ull<<30,8ull<<30,true};
        require(media::recommended_io_limits(ample,{true,{{0,media::StorageMedium::nvme}}}).per_volume==4,"NVMe policy");
        require(media::recommended_io_limits(ample,{true,{{0,media::StorageMedium::solid_state}}}).per_volume==2,"SSD policy");
        require(media::recommended_io_limits(ample,{true,{{0,media::StorageMedium::nvme},{1,media::StorageMedium::rotating}}}).per_volume==1,"Mixed topology policy");
        require(media::recommended_io_limits(ample,{}).per_volume==1,"Unknown topology policy");
        require(media::discover_volume_identity(std::filesystem::temp_directory_path()).has_value(),
                "Volume identity unavailable");
        const auto stamp=media::observe_storage_identity(std::filesystem::temp_directory_path());
        media::verify_storage_identity(std::filesystem::temp_directory_path(),stamp);
        const media::StorageObservation fixture_stamp{7,{true,{{3,media::StorageMedium::nvme}}}};
        media::require_same_storage(fixture_stamp,fixture_stamp);
        for(const auto& changed:{media::StorageObservation{8,fixture_stamp.topology},
                                 media::StorageObservation{7,{}},
                                 media::StorageObservation{7,{true,{{4,media::StorageMedium::nvme}}}}}){
            bool mismatch=false;
            try{media::require_same_storage(fixture_stamp,changed);}
            catch(const std::system_error& e){mismatch=media::classify_storage_error(e.code())==FaultKind::unavailable;}
            require(mismatch,"Changed storage observation accepted");
        }
        const auto observed=media::discover_storage_topology(std::filesystem::temp_directory_path());
        if(observed.complete)require(!observed.disks.empty(),"Empty complete topology");
        constexpr std::uint64_t gib=1024ull*1024*1024,mib=1024ull*1024;
        media::MemoryPressureController pressure;
        const media::HardwareResources healthy{16,8*gib,4*gib,true};
        const media::HardwareResources low{16,8*gib,512*mib,true};
        const media::HardwareResources critical{16,8*gib,32*mib,true};
        require(pressure.observe(healthy)==media::MemoryPressure::normal,"Healthy pressure policy");
        require(pressure.observe(low)==media::MemoryPressure::constrained,"Low pressure policy");
        require(pressure.observe(critical)==media::MemoryPressure::critical,"Critical pressure policy");
        for(int i=0;i<2;++i)
            require(pressure.observe(healthy)==media::MemoryPressure::critical,"Pressure recovered too early");
        require(pressure.observe(healthy)==media::MemoryPressure::constrained,"Pressure did not step down");
        for(int i=0;i<2;++i)
            require(pressure.observe(healthy)==media::MemoryPressure::constrained,"Pressure recovered too early");
        require(pressure.observe(healthy)==media::MemoryPressure::normal,"Healthy pressure not restored");
        require(pressure.observe({})==media::MemoryPressure::critical,"Unknown memory not conservative");
        const auto hw=media::discover_hardware();
        require(hw.logical_processors>0,"Hardware detection");
        const auto storage=media::discover_storage(std::filesystem::temp_directory_path());
        require(storage.capacity>0,"Storage detection");
        std::cout<<"Hardware and storage fault policy tests passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
