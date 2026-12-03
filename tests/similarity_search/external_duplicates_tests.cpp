#include "similarity_search/fingerprint_cache.hpp"
#include "system_security/private_workspace.hpp"
#include "similarity_search/duplicates.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>
namespace fs=std::filesystem;
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F>void reject(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}require(failed,"Expected rejection");}
struct Fixture{
    fs::path path;
    Fixture(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        path=fs::temp_directory_path()/("media-external-"+std::to_string(seed));
        require(fs::create_directory(path),"Fixture exists");
    }
    ~Fixture(){std::error_code ec;fs::remove_all(path,ec);}
};
void write(const fs::path& p,const std::string& value){
    std::ofstream out(p,std::ios::binary);out<<value;out.close();require(static_cast<bool>(out),"Fixture write");
}
std::set<fs::path> read(media::FingerprintCache& cache,std::uint64_t generation){
    std::set<fs::path> paths;
    media::ExternalCursor cursor{generation,{},{}};
    for(;;){
        const auto page=cache.external_duplicates_page(cursor,7);
        require(page.members.size()<=7,"Page exceeded bound");
        for(const auto& member:page.members)require(paths.insert(member.path).second,"Repeated member");
        if(!page.has_more)return paths;
        cursor=page.next;
    }
}
}
int main(){
    try{
        Fixture f;
        const auto root=f.path/"library";fs::create_directory(root);
        const auto work=media::create_private_workspace(f.path/"private");
        for(int i=0;i<257;++i)write(root/(std::to_string(i)+".jpg"),i<200?"same":std::to_string(i));
        write(root/"pair-a","pair");write(root/"pair-b","pair");
        std::error_code ec;fs::create_hard_link(root/"0.jpg",root/"alias.jpg",ec);
        const auto reference=media::find_exact_duplicates(media::scan(root),4);
        require(reference.complete()&&reference.groups.size()==2,"Reference failure");
        std::set<fs::path> expected;
        for(const auto& group:reference.groups)for(const auto& member:group.files)expected.insert(member.path);
        const auto db=work/"external.sqlite";
        std::uint64_t generation{};
        {
            media::FingerprintCache cache(db);
            const auto result=cache.refresh_external_duplicates(root);
            require(result.published&&result.groups==2&&result.members==202,"External result counts");
            require(result.hash_workers>=1&&result.hash_workers<=8&&result.queued_input_bytes<=2*1024*1024&&
                    result.queued_result_bytes<=2*1024*1024,"Pipeline quota exceeded");
            generation=result.generation;
            require(read(cache,generation)==expected,"External results differ from reference");
            for(auto point:{media::ExternalCheckpoint::candidate_staged,media::ExternalCheckpoint::member_verified,
                            media::ExternalCheckpoint::before_commit}){
                const auto failed=cache.refresh_external_duplicates(root,{},[&](auto at,std::uint64_t){
                    if(at==point)throw std::runtime_error("Injected checkpoint failure");
                });
                require(!failed.published&&read(cache,generation)==expected,"Failure published partial results");
            }
            // Simulate concurrent namespace changes immediately before the
            // final traversal. A previously published generation must survive.
            const auto added=root/"late-add.jpg";
            const auto extra=cache.refresh_external_duplicates(root,{},[&](auto at,std::uint64_t){
                if(at==media::ExternalCheckpoint::before_commit)write(added,"same");
            });
            require(!extra.published&&read(cache,generation)==expected,"Late addition escaped final traversal");
            fs::remove(added);
            const auto deleted=root/"256.jpg";
            const auto missing=cache.refresh_external_duplicates(root,{},[&](auto at,std::uint64_t){
                if(at==media::ExternalCheckpoint::before_commit)fs::remove(deleted);
            });
            require(!missing.published&&read(cache,generation)==expected,"Late deletion escaped final traversal");
            write(deleted,"256");
            const auto changed=cache.refresh_external_duplicates(root,{},[&](auto at,std::uint64_t){
                if(at==media::ExternalCheckpoint::before_commit)write(deleted,"changed-content");
            });
            require(!changed.published&&read(cache,generation)==expected,"Late change escaped final traversal");
            write(deleted,"256");
            cache.verify_database();
            std::stop_source stop;
            const auto cancelled=cache.refresh_external_duplicates(root,stop.get_token(),[&](auto at,std::uint64_t n){
                if(at==media::ExternalCheckpoint::candidate_staged&&n==17)stop.request_stop();
            });
            require(cancelled.cancelled&&!cancelled.published&&read(cache,generation)==expected,"Cancellation lost generation");
        }
        {
            media::FingerprintCache cache(db);
            require(read(cache,generation)==expected,"Persisted generation lost");
            auto settings=cache.load_settings();settings.value.workers=1;
            settings.value.io_global=1;settings.value.io_per_volume=1;
            static_cast<void>(cache.save_settings(settings.value,settings.generation));
            const auto next=cache.refresh_external_duplicates(root);
            require(next.hash_workers==1,"Configured worker limit ignored");
            require(next.published&&next.generation==generation+1,"Refresh generation");
            reject([&]{static_cast<void>(cache.external_duplicates_page({generation,{},{}}));});
            require(read(cache,next.generation)==expected,"Repeated result differs");
            cache.verify_database();
        }
        {
            media::FingerprintCache limited(work/"limited.sqlite");
            const auto pages=limited.database_usage().allocated_pages;
            static_cast<void>(limited.set_database_page_limit(pages));
            const auto failed=limited.refresh_external_duplicates(root);
            require(!failed.published&&!failed.issues.empty(),"External allocation ceiling ignored");
            reject([&]{static_cast<void>(limited.external_duplicates_page({1,{},{}}));});
            static_cast<void>(limited.set_database_page_limit(pages+4096));
            const auto recovered=limited.refresh_external_duplicates(root);
            require(recovered.published&&recovered.generation==1&&read(limited,1)==expected,
                "External recovery after capacity error failed");
        }
        std::cout<<"Disk-backed exact groups, paging, failure rollback and determinism passed.\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
