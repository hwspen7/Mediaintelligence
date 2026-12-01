#include "media/platform_resources.hpp"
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
        const auto hw=media::discover_hardware();
        require(hw.logical_processors>0,"Hardware detection");
        const auto storage=media::discover_storage(std::filesystem::temp_directory_path());
        require(storage.capacity>0,"Storage detection");
        std::cout<<"Hardware and storage fault policy tests passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
