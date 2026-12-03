#include "similarity_search/duplicates.hpp"
#include "system_security/io_faults.hpp"
#include "execution_runtime/resource_budget.hpp"
#include "file_transactions/rename_plan.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
template<class F> void must_throw(F action, const char* message) {
    try { action(); } catch (const std::exception&) { return; }
    throw std::runtime_error(message);
}
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto candidate = fs::temp_directory_path() /
                ("media-foundation-" + std::to_string(seed) + "-" + std::to_string(i));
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
void hash_tests(const fs::path& root) {
    const auto a = root / "a.jpg", b = root / "b.jpg", c = root / "c.jpg";
    write(a, "abc"); write(b, "abc"); write(c, "abd");
    const auto x = media::fingerprint(a), y = media::fingerprint(b), z = media::fingerprint(c);
    require(x.sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "SHA-256 known vector");
    require(x.sha256 == y.sha256 && x.sha256 != z.sha256, "Digest content distinction");
    require(!x.identity.same_object(y.identity), "Independent files have distinct identities");
    require(media::equal_contents(a, x.identity, b, y.identity), "Exact equality");
    require(!media::equal_contents(a, x.identity, c, z.identity), "Same size is not equality");
    const auto empty = root / "empty.jpg";
    write(empty, "");
    require(media::fingerprint(empty).sha256 ==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "Empty SHA-256");
    const auto large = root / "large.jpg", large_copy = root / "large-copy.jpg";
    const std::string data(800001, 'x');
    write(large, data); write(large_copy, data);
    const auto p = media::fingerprint(large), q = media::fingerprint(large_copy);
    require(media::equal_contents(large, p.identity, large_copy, q.identity), "Multi-block equality");
    using media::testing::IoFault;
    using media::testing::ScopedIoFault;
    {
        ScopedIoFault fault({IoFault::short_read,2,7});
        require(media::fingerprint(large).sha256==p.sha256,"Short read changed digest");
    }
    for(const auto mode:{IoFault::read_error,IoFault::premature_eof,IoFault::allocation_failure}){
        const auto before=media::reader_handle_budget().used();
        {
            ScopedIoFault fault({mode,1,1});
            must_throw([&]{static_cast<void>(media::fingerprint(large));},"Injected failure ignored");
        }
        require(media::reader_handle_budget().used()==before,"Fault leaked native handles");
        require(media::fingerprint(large).sha256==p.sha256,"Reader failed after fault scope");
    }
    write(b, "changed");
    must_throw([&] { static_cast<void>(media::equal_contents(a, x.identity, b, y.identity)); },
               "Stale identity must be rejected");
    std::stop_source stop;
    stop.request_stop();
    must_throw([&] { static_cast<void>(media::fingerprint(a, stop.get_token())); },
               "Pre-cancelled hashing must not succeed");
    must_throw([&] { media::FileReader reader(root); }, "Directory must not open as a regular file");
    must_throw([&] { media::FileReader reader(root / "missing"); }, "Missing file must fail");
}
void duplicate_tests(const fs::path& root) {
    write(root / "a.jpg", "duplicate");
    write(root / "b.png", "duplicate");
    write(root / "c.mp4", "different");
    write(root / "unique.jpg", "unique longer file");
    write(root / "empty-a.jpg", "");
    write(root / "empty-b.jpg", "");
    std::error_code ec;
    fs::create_hard_link(root / "a.jpg", root / "alias.jpg", ec);
    const bool alias = !ec;
    const auto inventory = media::scan(root);
    const auto single = media::find_exact_duplicates(inventory, 1);
    const auto parallel = media::find_exact_duplicates(inventory, 8);
    require(single.complete() && parallel.complete(), "Duplicate scans complete");
    require(single.groups.size() == 2 && parallel.groups.size() == 2, "Exact group count");
    require(single.hashed_files == (alias ? 6u : 5u), "Only same-size candidates hashed");
    require(single.hardlink_aliases == (alias ? 1u : 0u), "Hardlink accounting");
    for (std::size_t i = 0; i < single.groups.size(); ++i) {
        require(single.groups[i].files.size() == 2, "Alias is not a reclaimable copy");
        for (std::size_t j = 0; j < 2; ++j)
            require(single.groups[i].files[j].path == parallel.groups[i].files[j].path,
                    "Parallel results must be deterministic");
    }
    std::stop_source stop;
    stop.request_stop();
    require(media::find_exact_duplicates(inventory, 4, stop.get_token()).cancelled,
            "Duplicate scan cancellation");
    fs::remove(root / "b.png");
    require(!media::find_exact_duplicates(inventory, 4).complete(), "Disappearing candidate reported");
}
void rename_tests(const fs::path& root) {
    const auto a = root / "a.jpg", b = root / "b.jpg";
    write(a, "one"); write(b, "two");
    const auto before = media::fingerprint(a);
    const auto ok = media::plan_renames({{a, "photo_001.jpg"}, {b, "photo_002.jpg"}});
    require(ok.valid() && ok.entries.size() == 2, "Valid preview");
    require(ok.entries.front().identity == before.identity, "Preview binds source identity");
    require(!fs::exists(root / "photo_001.jpg"), "Preview must not modify filesystem");
    require(!media::plan_renames({{a, "b.jpg"}}).valid(), "Existing target rejected");
    require(!media::plan_renames({{a, "B.jpg"}}).valid(), "Case collision rejected");
    require(!media::plan_renames({{a, "new.jpg"}, {b, "NEW.jpg"}}).valid(), "Batch collision");
    require(!media::plan_renames({{a, "new.jpg"}, {a, "other.jpg"}}).valid(), "Repeated source");
    require(!media::plan_renames({{a, "new.png"}}).valid(), "Extension change rejected");
    require(!media::plan_renames({{a, "b.jpg"}, {b, "a.jpg"}}).valid(), "Cycles require executor");
    require(media::plan_renames({{a, "a.jpg"}}).entries.empty(), "No-op omitted");
    for (const auto* bad : {"", ".", "..", "CON.jpg", "NUL", "COM1.jpg", "LPT9.txt",
                            "CONIN$", "a:stream.jpg", "a?.jpg", "a.jpg.", "a.jpg ", "../a.jpg"}) {
        require(!media::valid_windows_filename(bad), "Invalid Windows name accepted");
    }
    require(media::valid_windows_filename(fs::path(u8"\u7167\u7247_001.jpg")), "Unicode filename");
    require(media::fingerprint(a).sha256 == before.sha256, "Original bytes preserved");
}
}
int main() {
    try {
        Sandbox sandbox;
        for (const auto* name : {"hash", "duplicates", "rename"})
            fs::create_directory(sandbox.path / name);
        hash_tests(sandbox.path / "hash");
        duplicate_tests(sandbox.path / "duplicates");
        rename_tests(sandbox.path / "rename");
        std::cout << "Foundation tests passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
