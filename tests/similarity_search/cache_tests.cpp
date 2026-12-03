#include "similarity_search/fingerprint_cache.hpp"
#include "similarity_search/duplicates.hpp"
#include "execution_runtime/parallel.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>
#endif

namespace fs = std::filesystem;
namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto candidate = fs::temp_directory_path() /
                ("media-cache-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(candidate)) { path = std::move(candidate); return; }
        }
        throw std::runtime_error("Cannot allocate test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
void raw_sql(const fs::path& path, const char* sql) {
    sqlite3* raw{};
    const auto name = path.u8string();
    const auto open_result = sqlite3_open_v2(reinterpret_cast<const char*>(name.c_str()),
        &raw, SQLITE_OPEN_READWRITE, nullptr);
    if (open_result != SQLITE_OK) {
        if (raw) sqlite3_close(raw);
        throw std::runtime_error("Open raw test database failed");
    }
    const auto result = sqlite3_exec(raw, sql, nullptr, nullptr, nullptr);
    sqlite3_close(raw);
    require(result == SQLITE_OK, "Raw SQL fixture failed");
}
void reject_db(const fs::path& path) {
    bool rejected = false;
    try { media::FingerprintCache cache(path); }
    catch (const std::exception&) { rejected = true; }
    require(rejected, "Unrecognized database was accepted");
}
}
int main() {
    try {
        Sandbox sandbox;
        const auto library = sandbox.path / "library";
        fs::create_directory(library);
        const auto database = sandbox.path / "cache.sqlite";
        const auto a = library / "a.jpg", b = library / "b.jpg", c = library / "c.jpg";
        write(a, "abc"); write(b, "abc"); write(c, "abd");
        const auto original = media::fingerprint(a);
        {
            media::FingerprintCache cache(database);
            const auto cold = cache.get(a);
            const auto warm = cache.get(a);
            require(!cold.hit && warm.hit, "Cold/warm cache behavior");
            require(warm.fingerprint.sha256 == original.sha256, "Cached hash mismatch");
            const auto first = media::find_exact_duplicates(media::scan(library), 4, {}, &cache);
            require(first.complete() && first.groups.size() == 1 &&
                    first.hashed_files == 2 && first.cache_hits == 1, "Initial indexed duplicate scan");
            const auto second = media::find_exact_duplicates(media::scan(library), 4, {}, &cache);
            require(second.complete() && second.groups.size() == 1 &&
                    second.hashed_files == 0 && second.cache_hits == 3, "Warm indexed duplicate scan");
            std::atomic_uint hits{};
            require(media::parallel_for(256, 8, {}, [&](std::size_t, std::stop_token stop) {
                if (cache.get(a, stop).hit) hits.fetch_add(1);
            }), "Concurrent cache lookup failed");
            require(hits.load() == 256, "Concurrent lookup missed stable record");
        }
        {
            media::FingerprintCache cache(database);
            require(cache.get(a).hit, "Persistent cache did not survive reopen");
            fs::rename(a, library / "old.jpg");
            write(a, "abc");
            require(!cache.get(a).hit, "Same-content replacement reused stale identity");
            write(b, "longer content");
            require(!cache.get(b).hit, "Modified file reused stale fingerprint");
            std::stop_source stop;
            stop.request_stop();
            bool cancelled = false;
            try { static_cast<void>(cache.get(a, stop.get_token())); }
            catch (const media::Cancelled&) { cancelled = true; }
            require(cancelled, "Cached read ignored cancellation");
        }
        // Corrupt a syntactically valid digest for an otherwise unchanged file.
        // A strict duplicate scan must repair the hint rather than miss a pair.
        const auto poison_a=library/"poison-a.jpg",poison_b=library/"poison-b.jpg";
        write(poison_a,"poison fixture");write(poison_b,"poison fixture");
        {
            media::FingerprintCache cache(database);
            static_cast<void>(cache.get(poison_a));
            static_cast<void>(cache.get(poison_b));
        }
        raw_sql(database,"UPDATE fingerprints SET digest='0000000000000000000000000000000000000000000000000000000000000000' WHERE path LIKE '%poison-a.jpg'");
        {
            media::FingerprintCache cache(database);
            media::Inventory input;
            input.files={{poison_a,media::MediaKind::image,14},{poison_b,media::MediaKind::image,14}};
            const auto hinted=media::find_exact_duplicates(input,2,{},&cache,nullptr,nullptr,media::CandidateCachePolicy::performance_hint);
            require(hinted.complete()&&hinted.groups.empty(),"Poisoned-cache fixture did not reproduce miss");
            const auto strict=media::find_exact_duplicates(input,2,{},&cache);
            require(strict.complete()&&strict.groups.size()==1&&strict.verified_cache_hits==1,
                "Strict cache mode missed a true pair");
            require(cache.get(poison_a).fingerprint.sha256==media::fingerprint(poison_a).sha256,"Poisoned digest not repaired");
        }
        const media::FeatureKey feature{std::string(64,'a'),"rgb",3};
        const media::FeatureKey other_model{std::string(64,'b'),"rgb",3};
        const std::array<float,3> vector{1,2,3};
        {
            media::FingerprintCache cache(database);
            cache.store_feature(original.sha256,feature,vector);
            require(!cache.load_feature(original.sha256,other_model),"Model compatibility ignored");
            cache.store_feature(original.sha256,other_model,vector);
            cache.verify_database();
        }
        {
            media::FingerprintCache cache(database);
            const auto loaded=cache.load_feature(original.sha256,feature);
            require(loaded && *loaded==std::vector<float>(vector.begin(),vector.end()),"Feature persistence failed");
            require(cache.prune_features(feature,1)==1 && !cache.load_feature(original.sha256,feature),
                    "Bounded feature pruning failed");
            require(cache.load_feature(original.sha256,other_model).has_value(),"Pruning removed unrelated features");
            cache.verify_database();
        }
        const auto migrated=sandbox.path/"migrated.sqlite";
        fs::copy_file(database,migrated);
        raw_sql(migrated,"DROP TABLE media_settings; PRAGMA user_version=1;");
        const media::RuntimeSettings config{4,3,1,1024};
        {
            media::FingerprintCache first(migrated);
            require(first.get(a).hit&&first.load_settings().generation==0,"Migration lost cache data");
            const auto saved=first.save_settings(config,0);
            require(saved.generation==1&&first.load_settings().value==config,"Configuration publication failed");
        }
        {
            media::FingerprintCache reopened(migrated);
            require(reopened.load_settings().generation==1&&reopened.load_settings().value==config,
                    "Configuration not durable");
            bool stale=false;
            try{static_cast<void>(reopened.save_settings({},0));}catch(const std::exception&){stale=true;}
            require(stale,"Stale configuration overwrote newer data");
            bool invalid=false;
            try{static_cast<void>(reopened.save_settings({4,2,3,1024},1));}catch(const std::exception&){invalid=true;}
            require(invalid&&reopened.load_settings().value==config,"Invalid configuration published");
            std::atomic_uint wins{};
            require(media::parallel_for(16,4,{},[&](std::size_t,std::stop_token){
                try{static_cast<void>(reopened.save_settings(config,1));++wins;}
                catch(const std::runtime_error&){}
            }),"Concurrent configuration test interrupted");
            require(wins==1&&reopened.load_settings().generation==2,"Concurrent configuration CAS failed");
        }
        const auto missing=sandbox.path/"missing-schema.sqlite";
        fs::copy_file(migrated,missing);
        raw_sql(missing,"DROP TABLE media_settings;");
        reject_db(missing);
        const auto future=sandbox.path/"future-schema.sqlite";
        fs::copy_file(migrated,future);
        raw_sql(future,"PRAGMA user_version=999;");
        const auto future_hash=media::fingerprint(future).sha256;
        reject_db(future);
        require(media::fingerprint(future).sha256==future_hash,"Unknown schema modified");
        const auto unrelated = sandbox.path / "unrelated.sqlite";
        write(unrelated, "not a database");
        const auto unrelated_hash = media::fingerprint(unrelated).sha256;
        reject_db(unrelated);
        require(media::fingerprint(unrelated).sha256 == unrelated_hash, "Unrelated file modified");
        const auto foreign = sandbox.path / "foreign.sqlite";
        std::string foreign_header(100, '\0');
        foreign_header.replace(0, 15, "SQLite format 3");
        write(foreign, foreign_header);
        const auto foreign_hash = media::fingerprint(foreign).sha256;
        reject_db(foreign);
        require(media::fingerprint(foreign).sha256 == foreign_hash, "Foreign database header changed");
        const auto empty = sandbox.path / "empty.sqlite";
        write(empty, "");
        reject_db(empty);
        require(fs::file_size(empty) == 0, "Existing empty file modified");
        const auto tampered = sandbox.path / "tampered.sqlite";
        fs::copy_file(database, tampered);
        raw_sql(tampered, "CREATE TRIGGER unexpected AFTER INSERT ON fingerprints "
                          "BEGIN DELETE FROM fingerprints; END;");
        reject_db(tampered);
        const auto malformed = sandbox.path / "malformed.sqlite";
        fs::copy_file(database, malformed);
        raw_sql(malformed, "ALTER TABLE fingerprints ADD COLUMN unexpected TEXT");
        reject_db(malformed);
        const auto alias = sandbox.path / "alias.sqlite";
        std::error_code link_error;
        fs::create_hard_link(database, alias, link_error);
        if (!link_error) {
            reject_db(alias);
            reject_db(database);
            fs::remove(alias);
            media::FingerprintCache restored(database);
            require(restored.get(a).hit, "Database not reusable after alias removal");
        } else std::cout << "Hardlink fixture unavailable: " << link_error.message() << '\n';
        std::cout << "Persistent fingerprint cache tests passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
