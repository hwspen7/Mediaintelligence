#include "file_transactions/transaction.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
#ifdef _WIN32
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto p = fs::temp_directory_path() /
                ("media-transaction-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Unable to create test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary);
    out << text;
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
media::RenameEntry preview(const fs::path& dir) {
    auto p = media::plan_renames({{dir / "source.jpg", "target.jpg"}});
    require(p.valid() && p.entries.size() == 1, "Preview failed");
    return p.entries.front();
}
void before(media::RenameCheckpoint point) {
    if (point == media::RenameCheckpoint::intent_flushed) std::_Exit(77);
}
void after(media::RenameCheckpoint point) {
    if (point == media::RenameCheckpoint::file_renamed) std::_Exit(78);
}
DWORD child(const fs::path& executable, const fs::path& dir, const wchar_t* mode) {
    std::wstring command = L"\"" + executable.native() + L"\" " + mode +
        L" \"" + dir.native() + L"\"";
    STARTUPINFOW info{};
    info.cb = sizeof(info);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &info, &process))
        throw std::runtime_error("CreateProcess failed");
    CloseHandle(process.hThread);
    if (WaitForSingleObject(process.hProcess, 20000) != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, 99);
        WaitForSingleObject(process.hProcess, INFINITE);
        CloseHandle(process.hProcess);
        throw std::runtime_error("Child transaction timed out");
    }
    DWORD code{};
    const auto ok = GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    require(ok != FALSE, "GetExitCodeProcess failed");
    return code;
}
void interruption(const fs::path& exe, const fs::path& dir, bool apply) {
    fs::create_directory(dir);
    write(dir / "source.jpg", "original bytes");
    const auto original = media::fingerprint(dir / "source.jpg").sha256;
    require(child(exe, dir, apply ? L"after" : L"before") == (apply ? 78u : 77u),
            "Child did not terminate at requested checkpoint");
    const auto journal = dir / "operation.media-intent";
    require(media::inspect_rename_journal(journal) ==
            (apply ? media::RenameState::applied : media::RenameState::not_applied),
            "Recovery inspection misclassified interrupted operation");
    require(fs::exists(dir / (apply ? "target.jpg" : "source.jpg")), "Source bytes lost");
    require(!fs::exists(dir / (apply ? "source.jpg" : "target.jpg")), "Unexpected duplicate path");
    require(media::fingerprint(dir / (apply ? "target.jpg" : "source.jpg")).sha256 == original,
            "Content changed after interruption");
    if (!apply) {
        write(dir / "target.jpg", "external file");
        require(media::inspect_rename_journal(journal) == media::RenameState::conflict,
                "Recovery ignored destination collision");
    }
    std::ofstream corrupt(journal, std::ios::binary | std::ios::app);
    corrupt << "corruption";
    corrupt.close();
    require(media::inspect_rename_journal(journal) == media::RenameState::invalid_journal,
            "Corrupt journal accepted");
}
template<class F> void must_fail(F task) {
    bool caught = false;
    try { task(); } catch (const std::exception&) { caught = true; }
    require(caught, "Unsafe transaction unexpectedly succeeded");
}
fs::path race_directory;
void late_collision(media::RenameCheckpoint point) {
    if (point != media::RenameCheckpoint::intent_flushed) return;
    const auto journal = race_directory / "operation.media-intent";
    require(DeleteFileW(journal.c_str()) == FALSE, "Open intent was deletable");
    write(race_directory / "target.jpg", "late external file");
}
void race(const fs::path& root) {
    fs::create_directory(root);
    race_directory = root;
    const auto a = root / "source.jpg", b = root / "target.jpg";
    const auto journal = root / "operation.media-intent";
    write(a, "original");
    const auto source_hash = media::fingerprint(a).sha256;
    const auto plan = preview(root);
    must_fail([&] { media::execute_journaled_rename(plan, journal, late_collision); });
    require(fs::exists(a) && fs::exists(b), "Late collision removed a file");
    require(media::fingerprint(a).sha256 == source_hash, "Source changed in late collision");
    std::ifstream in(b, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    require(text == "late external file", "Late destination was overwritten");
    require(media::inspect_rename_journal(journal) == media::RenameState::conflict,
            "Late collision was not visible during recovery");
}
void collision(const fs::path& root) {
    fs::create_directory(root);
    const auto a = root / "source.jpg", b = root / "target.jpg";
    const auto journal = root / "operation.media-intent";
    write(a, "original");
    const auto plan = preview(root);
    write(b, "existing");
    const auto existing = media::fingerprint(b).sha256;
    must_fail([&] { media::execute_journaled_rename(plan, journal); });
    require(media::fingerprint(b).sha256 == existing && fs::exists(a), "Overwrite or loss");
    fs::remove(b);
    write(journal, "unrelated journal");
    must_fail([&] { media::execute_journaled_rename(plan, journal); });
    require(fs::exists(a) && !fs::exists(b), "Journal collision caused mutation");
    fs::remove(journal);
    write(a, "modified source");
    must_fail([&] { media::execute_journaled_rename(plan, journal); });
    require(fs::exists(a) && !fs::exists(b), "Stale plan caused mutation");
    std::error_code ec;
    fs::create_hard_link(a, root / "alias.jpg", ec);
    if (!ec) {
        auto linked = preview(root);
        must_fail([&] { media::execute_journaled_rename(linked, journal); });
        require(fs::exists(a) && fs::exists(root / "alias.jpg"), "Hardlink changed");
    } else std::cout << "Hardlink fixture unavailable: " << ec.message() << '\n';
}
#endif
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc == 3) {
            const fs::path dir(argv[2]);
            const std::wstring mode(argv[1]);
            if (mode != L"before" && mode != L"after") return 2;
            media::execute_journaled_rename(preview(dir), dir / "operation.media-intent",
                                           mode == L"before" ? before : after);
            return 3;
        }
        Sandbox sandbox;
        interruption(fs::absolute(argv[0]), sandbox.path / "before", false);
        interruption(fs::absolute(argv[0]), sandbox.path / "after", true);
        collision(sandbox.path / "collision");
        race(sandbox.path / "late-collision");
        const auto normal = sandbox.path / "normal";
        fs::create_directory(normal);
        write(normal / "source.jpg", "normal bytes");
        const auto hash = media::fingerprint(normal / "source.jpg").sha256;
        media::execute_journaled_rename(preview(normal), normal / "operation.media-intent");
        require(media::inspect_rename_journal(normal / "operation.media-intent") ==
                media::RenameState::applied, "Successful rename not recognized");
        require(media::fingerprint(normal / "target.jpg").sha256 == hash, "Content changed");
        const auto relocated_journal = normal / "different.media-intent";
        fs::copy_file(normal / "operation.media-intent", relocated_journal);
        require(media::inspect_rename_journal(relocated_journal) == media::RenameState::invalid_journal,
                "Copied journal was accepted at a different path");
        std::cout << "Windows transaction and process-interruption tests passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#else
int main() {
    try {
        bool rejected = false;
        try { media::execute_journaled_rename({}, {}); }
        catch (const std::exception&) { rejected = true; }
        require(rejected, "Unsupported platform must reject mutation");
        require(media::inspect_rename_journal({}) == media::RenameState::invalid_journal,
                "Unsupported platform must reject inspection");
        std::cout << "Windows-only transaction interface fails closed on Linux.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
#endif
