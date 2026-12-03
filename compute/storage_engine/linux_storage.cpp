#include "storage_engine/linux_storage.hpp"
#ifdef __linux__
#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace media {
namespace fs=std::filesystem;
namespace {
std::uint32_t disk_number(unsigned major,unsigned minor){
    if(major>4095u||minor>1048575u)throw std::runtime_error("Block device number out of range");
    return (static_cast<std::uint32_t>(major)<<20)|static_cast<std::uint32_t>(minor);
}
bool inside(const fs::path& root,const fs::path& path){
    auto r=root.begin(),p=path.begin();
    while(r!=root.end()&&p!=path.end()&&*r==*p){++r;++p;}
    return r==root.end();
}
class Resolver {
    fs::path devices_,virtual_;
    std::map<std::uint32_t,StorageMedium> disks_;
    std::set<fs::path> active_,completed_;
    unsigned visits_{};
    fs::path canonical_device(const fs::path& path) const{
        const auto resolved=fs::canonical(path);
        if(!inside(devices_,resolved)||resolved==devices_)
            throw std::runtime_error("Block path escaped sysfs devices");
        return resolved;
    }
    void visit(const fs::path& input,unsigned depth){
        if(depth>32||++visits_>256)throw std::runtime_error("Block topology exceeds policy");
        auto path=canonical_device(input);
        if(fs::exists(path/"partition"))path=canonical_device(path.parent_path());
        if(completed_.contains(path))return;
        if(!active_.insert(path).second)throw std::runtime_error("Cyclic block topology");
        bool has_slaves=false;
        for(const auto& slave:fs::directory_iterator(path/"slaves")){
            has_slaves=true;
            visit(slave.path(),depth+1);
        }
        if(!has_slaves){
            // Loop, ram, zram and unmapped virtual devices are not physical
            // disks. Do not invent an underlying physical identity.
            if(inside(virtual_,path)||!fs::exists(path/"device"))
                throw std::runtime_error("Physical block device unavailable");
            unsigned major{},minor{},rotational{};
            char colon{};
            std::ifstream id(path/"dev");
            if(!(id>>major>>colon>>minor)||colon!=':')
                throw std::runtime_error("Invalid block device number");
            id>>std::ws;
            if(!id.eof())throw std::runtime_error("Unexpected block device number data");
            std::ifstream queue(path/"queue"/"rotational");
            if(!(queue>>rotational)||rotational>1)
                throw std::runtime_error("Unknown block rotational property");
            queue>>std::ws;
            if(!queue.eof())throw std::runtime_error("Unexpected rotational property data");
            const auto medium=rotational?StorageMedium::rotating:
                path.filename().string().starts_with("nvme")?StorageMedium::nvme:StorageMedium::solid_state;
            const auto number=disk_number(major,minor);
            if(const auto found=disks_.find(number);found!=disks_.end()&&found->second!=medium)
                throw std::runtime_error("Conflicting block observations");
            disks_[number]=medium;
            if(disks_.size()>64)throw std::runtime_error("Physical disk count exceeds policy");
        }
        active_.erase(path);completed_.insert(path);
    }
public:
    explicit Resolver(const fs::path& sysfs):devices_(fs::canonical(sysfs/"devices")),virtual_(devices_/"virtual"/"block"){}
    StorageTopology resolve(const fs::path& start){
        visit(start,0);
        StorageTopology result;
        for(const auto& [number,medium]:disks_)result.disks.push_back({number,medium});
        result.complete=!result.disks.empty();
        return result;
    }
};
}
StorageTopology discover_linux_block_topology(const fs::path& sysfs,unsigned major,unsigned minor){
    try{
        static_cast<void>(disk_number(major,minor));
        Resolver resolver(sysfs);
        return resolver.resolve(sysfs/"dev"/"block"/(std::to_string(major)+":"+std::to_string(minor)));
    }catch(const std::filesystem::filesystem_error&){return {};}
    catch(const std::runtime_error&){return {};}
}
}
#endif
