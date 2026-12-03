#include "similarity_search/fingerprint_cache.hpp"
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#ifdef _WIN32
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>
#endif
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
struct Db {
    sqlite3* value{};
    explicit Db(const fs::path& path){
        const auto name=path.u8string();
        if(sqlite3_open_v2(reinterpret_cast<const char*>(name.c_str()),&value,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr)!=SQLITE_OK){
            if(value)sqlite3_close(value);
            throw std::runtime_error("Open fixture database failed");
        }
    }
    ~Db(){sqlite3_close(value);}
    void exec(const std::string& sql){
        if(sqlite3_exec(value,sql.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(value));
    }
    int scalar(const char* sql){
        sqlite3_stmt* row{};
        if(sqlite3_prepare_v2(value,sql,-1,&row,nullptr)!=SQLITE_OK)throw std::runtime_error("Prepare fixture query");
        const auto ok=sqlite3_step(row)==SQLITE_ROW;
        const auto result=ok?sqlite3_column_int(row,0):-1;
        sqlite3_finalize(row);require(ok,"Read fixture query");
        return result;
    }
};
struct Fixture{
    fs::path path;
    Fixture(){
        path=fs::temp_directory_path()/("media-schema-history-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(path),"Create fixture directory");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
}
int main(int argc,char** argv){
    try{
        require(argc==2,"Expected schema fixture directory");
        Fixture fixture;
        const std::array names{"fingerprints","inventory","features","diagnostics","feature-jobs","external"};
        for(const auto* name:names){
            std::ifstream input(fs::path(argv[1])/(std::string(name)+".sql"),std::ios::binary);
            require(static_cast<bool>(input),"Historical schema fixture missing");
            const std::string schema((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
            const auto path=fixture.path/(std::string(name)+".sqlite");
            {
                Db db(path);db.exec(schema);
                db.exec("INSERT INTO fingerprints VALUES('historical-path','historical-identity','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa')");
                if(db.scalar("SELECT count(*) FROM sqlite_master WHERE name='media_features'"))
                    db.exec("INSERT INTO media_features VALUES('aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa','bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb','rgb',2,X'0000803f00000040')");
                require(db.scalar("PRAGMA user_version")==1,"Unexpected historical marker");
            }
            {
                media::FingerprintCache cache(path);cache.verify_database();
                require(cache.load_settings().generation==0,"Unexpected migrated config");
                const media::FeatureKey key{std::string(64,'b'),"rgb",2};
                const auto feature=cache.load_feature(std::string(64,'a'),key);
                const bool has_feature=std::string_view(name)!="fingerprints"&&std::string_view(name)!="inventory";
                require(feature.has_value()==has_feature,"Historical feature lost or invented");
                if(feature)require(*feature==std::vector<float>{1,2},"Historical feature changed");
            }
            {
                Db db(path);
                require(db.scalar("PRAGMA user_version")==2&&db.scalar("SELECT count(*) FROM sqlite_master WHERE type='table'")==10,"Incomplete migrated schema");
                require(db.scalar("SELECT count(*) FROM fingerprints WHERE path='historical-path' AND identity='historical-identity' AND digest='aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'")==1,"Historical fingerprint lost");
            }
            {media::FingerprintCache cache(path);cache.verify_database();}
        }
        std::cout<<"Six historical schema shapes migrated and reopened successfully.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
