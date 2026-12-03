#include "system_security/integrity.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#ifndef _WIN32
#include <sys/xattr.h>
#include <sys/stat.h>
#include <cerrno>
#endif
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
struct Fixture{
    fs::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        for(int i=0;i<100;++i){
            auto p=fs::temp_directory_path()/("media-metadata-"+std::to_string(seed)+"-"+std::to_string(i));
            if(fs::create_directory(p)){path=p;return;}
        }
        throw std::runtime_error("Fixture unavailable");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
void write(const fs::path& path,const std::string& data){
    std::ofstream out(path,std::ios::binary);out<<data;out.close();require(static_cast<bool>(out),"Fixture write failed");
}
}
int main(){
    try{
        Fixture f;
        const auto file=f.path/"image.jpg";
        write(file,"abc");
        const auto before=media::audit_file(file);
        require(before.content.identity.size==3&&before.metadata.links==1&&
                before.metadata.access_policy_digest.size()==64,"Missing audit metadata");
        require(media::verify_file_audit(file,before),"Unchanged audit rejected");
#ifdef _WIN32
        write(fs::path(file.native()+L":fixture"),"sidecar");
        const auto after=media::audit_file(file);
        require(after.content.sha256==before.content.sha256&&after.metadata.auxiliary.size()==1&&
            after.metadata.auxiliary.front().size==7&&after.metadata.auxiliary.front().digest.empty(),
            "Named stream inventory mismatch");
#else
        require(setxattr(file.c_str(),"user.media_fixture","sidecar",7,0)==0,"Set xattr fixture failed");
        const auto after=media::audit_file(file);
        require(after.content.sha256==before.content.sha256,"Primary digest changed with xattr");
        bool found=false;
        for(const auto& item:after.metadata.auxiliary)
            if(item.name=="user.media_fixture")found=item.size==7&&item.digest.size()==64;
        require(found,"Extended attribute evidence missing");
        require(chmod(file.c_str(),0600)==0,"Set mode fixture failed");
#endif
        require(!media::verify_file_audit(file,before),"Metadata change accepted as unchanged");
        const auto updated=media::audit_file(file);
        require(media::verify_file_audit(file,updated),"Updated audit failed");
        std::cout<<"Stable metadata and content audit tests passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
