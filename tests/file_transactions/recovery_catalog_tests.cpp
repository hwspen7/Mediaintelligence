#include "file_transactions/recovery_catalog.hpp"
#include "file_transactions/transfer.hpp"
#include "file_transactions/batch_rename.hpp"
#include "file_transactions/transaction.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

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
                ("media-catalog-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Cannot create test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary);
    out << data;
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
}
int main() {
    try {
        Sandbox sandbox;
        const auto root = sandbox.path / "library";
        fs::create_directories(root / "archive");
        write(root / "a.jpg", "first");
        write(root / "b.jpg", "second");
        write(root / "c.jpg", "third");
        write(root / "d.jpg", "fourth");
        write(root / "invalid.media-transfer", "invalid");
        write(root / "abandoned.media-partial", "partial");
#ifdef _WIN32
        const auto single = media::plan_renames({{root / "a.jpg", "single.jpg"}});
        require(single.valid() && single.entries.size() == 1, "Rename preview failed");
        media::execute_journaled_rename(single.entries.front(), root / "single.media-intent");
        const auto batch = media::plan_batch_rename({{root / "b.jpg", "c.jpg"},
            {root / "c.jpg", "b.jpg"}}, root / "cycle.media-batch");
        require(batch.valid(), "Batch preview failed");
        media::execute_batch_rename(batch);
        const auto copy = media::plan_transfer(media::TransferKind::copy, root / "d.jpg",
            root / "archive" / "copy.jpg", root / "archive" / "copy.media-transfer");
        media::execute_transfer(copy);
#else
        write(root / "single.media-intent", "unsupported");
        write(root / "cycle.media-batch", "unsupported");
        write(root / "archive" / "copy.media-transfer", "unsupported");
#endif
        const auto before = media::scan(root);
        std::map<fs::path, std::string> hashes;
        for (const auto& file : before.files)
            hashes.emplace(file.path, media::fingerprint(file.path).sha256);
        std::map<fs::path, media::JournalStatus> records;
        const auto summary = media::discover_journals(root, [&](const media::JournalRecord& record) {
            require(records.emplace(record.path.filename(), record.status).second, "Repeated journal");
            return true;
        });
        require(summary.complete() && records.size() == 4, "Journal discovery mismatch");
#ifdef _WIN32
        require(records.at("single.media-intent") == media::JournalStatus::applied &&
                records.at("cycle.media-batch") == media::JournalStatus::applied &&
                records.at("copy.media-transfer") == media::JournalStatus::matching_copy &&
                records.at("invalid.media-transfer") == media::JournalStatus::invalid,
                "Journal classification mismatch");
#else
        for (const auto& record : records)
            require(record.second == media::JournalStatus::unsupported, "Unsupported journal classification");
#endif
        const auto after = media::scan(root);
        require(after.files.size() == hashes.size(), "Inspection changed file count");
        for (const auto& file : after.files)
            require(hashes.at(file.path) == media::fingerprint(file.path).sha256,
                    "Inspection changed file bytes");
        std::size_t seen = 0;
        const auto stopped = media::discover_journals(root, [&](const media::JournalRecord&) {
            ++seen;
            return false;
        });
        require(stopped.cancelled && seen == 1, "Catalog visitor cancellation failed");
        std::cout << "Read-only recovery catalog tests passed.\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
