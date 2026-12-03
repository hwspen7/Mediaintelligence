#include "similarity_search/fingerprint_cache.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <set>

namespace fs = std::filesystem;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto p = fs::temp_directory_path() /
                ("media-index-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Cannot create test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
}
int main() {
    try {
        Sandbox sandbox;
        const auto root = sandbox.path / "library", other = sandbox.path / "other";
        fs::create_directory(root);
        fs::create_directory(other);
        const auto db = sandbox.path / "index.sqlite";
        write(root / "a.jpg", "one");
        write(root / "b.mp4", "two");
        write(root / "c.txt", "three");
        {
            media::FingerprintCache cache(db);
            require(!cache.inventory_snapshot(root).exists, "Unindexed root found");
            auto first = cache.refresh_inventory(root);
            require(first.published && first.added == 3 && first.generation == 1, "Initial refresh");
            auto snap = cache.inventory_snapshot(root);
            require(snap.exists && snap.files.size() == 3 && snap.generation == 1, "Initial snapshot");
            auto warm = cache.refresh_inventory(root);
            require(warm.published && warm.unchanged == 3 && warm.added == 0 && warm.generation == 2,
                    "Unchanged refresh");
            fs::remove(root / "c.txt");
            write(root / "a.jpg", "changed");
            write(root / fs::path(u8"\u7167\u7247.png"), "image");
            auto update = cache.refresh_inventory(root);
            require(update.published && update.added == 1 && update.changed == 1 &&
                    update.unchanged == 1 && update.removed == 1 && update.generation == 3,
                    "Incremental refresh accounting");
            require(cache.inventory_snapshot(root).files.size() == 3, "Pruned snapshot");
            auto empty = cache.refresh_inventory(other);
            require(empty.published && empty.added == 0 && cache.inventory_snapshot(other).exists &&
                    cache.inventory_snapshot(other).files.empty(), "Empty root snapshot");
            require(!cache.refresh_inventory(sandbox.path).published, "Database inside root accepted");
            std::stop_source stop;
            stop.request_stop();
            fs::remove(root / "b.mp4");
            auto cancelled = cache.refresh_inventory(root, stop.get_token());
            require(cancelled.cancelled && !cancelled.published, "Cancelled refresh published");
            require(cache.inventory_snapshot(root).generation == 3 &&
                    cache.inventory_snapshot(root).files.size() == 3, "Cancelled refresh lost prior snapshot");
            fs::rename(root, sandbox.path / "missing-root");
            require(!cache.refresh_inventory(root).published &&
                    cache.inventory_snapshot(root).generation == 3, "Missing root erased prior snapshot");
            fs::rename(sandbox.path / "missing-root", root);
        }
        {
            media::FingerprintCache cache(db);
            auto snap = cache.inventory_snapshot(root);
            require(snap.generation == 3 && snap.files.size() == 3, "Snapshot not persistent");
            const auto update = cache.refresh_inventory(root);
            require(update.published && update.removed == 1 && update.generation == 4,
                    "Reopened refresh failed");
            require(cache.inventory_snapshot(other).generation == 1, "Independent root changed");
            for (int i = 0; i < 1024; ++i)
                write(root / (std::to_string(i) + ".jpg"), "fixture");
            const auto old_page = cache.inventory_page({root, 0, {}}, 1);
            require(old_page.exists && old_page.has_more && old_page.files.size() == 1,
                    "First page failed");
            const auto bulk = cache.refresh_inventory(root);
            require(bulk.published && bulk.added == 1024 && bulk.unchanged == 2 &&
                    cache.inventory_snapshot(root).files.size() == 1026, "Bulk refresh mismatch");
            bool stale = false;
            try { static_cast<void>(cache.inventory_page(old_page.next, 1)); }
            catch (const std::runtime_error&) { stale = true; }
            require(stale, "Stale cursor accepted");
            std::set<fs::path> seen;
            media::InventoryCursor cursor{root, 0, {}};
            for (std::size_t i = 0; i < 100; ++i) {
                const auto page = cache.inventory_page(cursor, 37);
                require(page.exists && page.next.generation == bulk.generation &&
                        page.files.size() <= 37, "Page size or generation mismatch");
                for (const auto& row : page.files)
                    require(seen.insert(row.file.path).second, "Repeated paginated file");
                cursor = page.next;
                if (!page.has_more) break;
            }
            const auto full = cache.inventory_snapshot(root);
            require(seen.size() == full.files.size(), "Pagination lost files");
            for (const auto& row : full.files)
                require(seen.contains(row.file.path), "Paginated record differs");
            require(cache.inventory_page(cursor, 37).files.empty(), "End cursor repeated rows");
            require(cache.inventory_page({other, 0, {}}, 1).files.empty(), "Empty root pagination");
            require(!cache.inventory_page({root / "unknown", 0, {}}, 1).exists, "Unknown root pagination");
            bool invalid = false;
            try { static_cast<void>(cache.inventory_page({root, 0, {}}, 4097)); }
            catch (const std::invalid_argument&) { invalid = true; }
            require(invalid, "Oversized page accepted");
            // Fail after real staged database writes, not merely before scanning.
            for (int i = 0; i < 32; ++i)
                write(root / ("new-" + std::to_string(i) + ".jpg"), "new fixture");
            const auto stable = cache.inventory_snapshot(root);
            std::size_t staged = 0;
            const auto failed = cache.refresh_inventory(root, {}, [&](const media::MediaFile&) {
                if (++staged == 17) throw std::runtime_error("Injected mid-transaction failure");
            });
            require(!failed.published && !failed.cancelled && !failed.issues.empty() &&
                    failed.added == 0 && failed.changed == 0 && failed.unchanged == 0 &&
                    failed.removed == 0 && staged == 17, "Partial refresh failure not rolled back");
            auto after = cache.inventory_snapshot(root);
            require(after.generation == stable.generation && after.files.size() == stable.files.size(),
                    "Failure published a partial generation");
            for (std::size_t i = 0; i < stable.files.size(); ++i)
                require(after.files[i].file.path == stable.files[i].file.path &&
                        after.files[i].identity_key == stable.files[i].identity_key,
                        "Failure changed prior index rows");
            std::stop_source mid;
            staged = 0;
            const auto interrupted = cache.refresh_inventory(root, mid.get_token(),
                [&](const media::MediaFile&) { if (++staged == 23) mid.request_stop(); });
            require(interrupted.cancelled && !interrupted.published && staged == 23 &&
                    interrupted.added == 0 && interrupted.unchanged == 0,
                    "Mid-transaction cancellation published counts");
            after = cache.inventory_snapshot(root);
            require(after.generation == stable.generation && after.files.size() == stable.files.size(),
                    "Cancellation published partial generation");
            const auto successful = cache.refresh_inventory(root);
            require(successful.published && successful.added == 32 &&
                    successful.generation == stable.generation + 1, "Recovery after rollback failed");
        }
        std::cout << "Persistent media inventory tests passed.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
