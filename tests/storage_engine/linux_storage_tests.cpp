#include "storage_engine/linux_storage.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace fs=std::filesystem;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
#ifdef __linux__
struct Fixture{
    fs::path root;
    Fixture(){
        root=fs::temp_directory_path()/("media-sysfs-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(root),"Create fixture");
        fs::create_directories(root/"dev"/"block");
        fs::create_directories(root/"devices"/"virtual"/"block");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(root,ec);}
};
void write(const fs::path& path,const char* text){
    std::ofstream out(path);out<<text<<'\n';out.close();require(static_cast<bool>(out),"Write sysfs fixture");
}
fs::path physical(const fs::path& root,const char* name,const char* device,const char* rotational){
    const auto disk=root/"devices"/"pci"/"block"/name;
    fs::create_directories(disk/"queue");fs::create_directory(disk/"device");fs::create_directory(disk/"slaves");
    write(disk/"dev",device);write(disk/"queue"/"rotational",rotational);
    fs::create_directory_symlink(disk,root/"dev"/"block"/device);
    return disk;
}
#endif
}
int main(){
    try{
#ifdef __linux__
        Fixture fixture;
        const auto sda=physical(fixture.root,"sda","8:0","1");
        const auto nvme=physical(fixture.root,"nvme0n1","259:0","0");
        const auto part=sda/"sda1";fs::create_directory(part);write(part/"partition","1");
        fs::create_directory_symlink(part,fixture.root/"dev"/"block"/"8:1");
        const auto whole=media::discover_linux_block_topology(fixture.root,8,0);
        require(whole.complete&&whole.disks.size()==1&&whole.disks[0].medium==media::StorageMedium::rotating,"Physical disk mapping failed");
        require(media::discover_linux_block_topology(fixture.root,8,1)==whole,"Partition did not map to whole disk");
        const auto mapper=fixture.root/"devices"/"virtual"/"block"/"dm-0";
        fs::create_directories(mapper/"slaves");
        fs::create_directory_symlink(part,mapper/"slaves"/"sda1");
        fs::create_directory_symlink(nvme,mapper/"slaves"/"nvme0n1");
        fs::create_directory_symlink(mapper,fixture.root/"dev"/"block"/"253:0");
        const auto span=media::discover_linux_block_topology(fixture.root,253,0);
        require(span.complete&&span.disks.size()==2&&span.disks[1].medium==media::StorageMedium::nvme,"Spanning mapper failed");
        fs::create_directory_symlink(mapper,mapper/"slaves"/"cycle");
        require(!media::discover_linux_block_topology(fixture.root,253,0).complete,"Cyclic mapper accepted");
        fs::remove(mapper/"slaves"/"cycle");
        fs::remove_all(nvme);
        require(!media::discover_linux_block_topology(fixture.root,253,0).complete,"Missing device accepted");
        const auto loop=fixture.root/"devices"/"virtual"/"block"/"loop0";
        fs::create_directories(loop/"slaves");
        fs::create_directory_symlink(loop,fixture.root/"dev"/"block"/"7:0");
        require(!media::discover_linux_block_topology(fixture.root,7,0).complete,"Virtual loop invented physical mapping");
        require(!media::discover_linux_block_topology(fixture.root,0,1).complete,"Unknown block mapping accepted");
        std::cout<<"Linux physical, partition, mapper, removal and cycle fixtures passed.\n";
#else
        require(!media::StorageTopology{}.complete,"Unknown topology policy");
        std::cout<<"Linux sysfs fixture is not applicable to this platform.\n";
#endif
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
