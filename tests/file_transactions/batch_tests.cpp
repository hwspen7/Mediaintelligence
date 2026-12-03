#include "file_transactions/batch_rename.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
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
template<class F> void must_fail(F action) {
    bool failed = false;
    try { action(); } catch (const std::exception&) { failed = true; }
    require(failed, "Unsafe batch succeeded");
}
#ifdef _WIN32
struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto p = fs::temp_directory_path() /
                ("media-batch-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Cannot create test directory");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& p, const std::string& bytes) {
    std::ofstream out(p, std::ios::binary);
    out << bytes;
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
std::string hash(const fs::path& p) { return media::fingerprint(p).sha256; }
fs::path journal(const fs::path& root) { return root / "operation.media-batch"; }
void setup(const fs::path& root) {
    fs::create_directory(root);
    write(root / "a.jpg", "first");
    write(root / "b.jpg", "second");
    write(root / "c.jpg", "third");
}
media::BatchPlan cycle(const fs::path& root) {
    auto p = media::plan_batch_rename({{root / "a.jpg", "b.jpg"}, {root / "b.jpg", "c.jpg"},
                                      {root / "c.jpg", "a.jpg"}}, journal(root));
    require(p.valid() && p.entries.size() == 3, "Cycle preview failed");
    return p;
}
void verify(const fs::path& root, const media::BatchPlan& plan, bool applied) {
    for (const auto& e : plan.entries) {
        const auto& p = applied ? e.destination : e.source;
        const auto actual = media::fingerprint(p);
        require(actual.sha256 == e.fingerprint.sha256 &&
                actual.identity.same_object(e.fingerprint.identity), "Content or identity lost");
        require(!fs::exists(e.staging), "Staging path remains");
    }
    require(media::inspect_batch_rename(journal(root)) ==
            (applied ? media::BatchState::applied : media::BatchState::original),
            "Batch state mismatch");
}
void stop_at_intent(media::BatchCheckpoint point, std::size_t) {
    if (point == media::BatchCheckpoint::intent_flushed) std::_Exit(80);
}
void stop_at_stage(media::BatchCheckpoint point, std::size_t index) {
    if (point == media::BatchCheckpoint::staged && index == 0) std::_Exit(81);
}
void stop_at_publish(media::BatchCheckpoint point, std::size_t index) {
    if (point == media::BatchCheckpoint::published && index == 0) std::_Exit(82);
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
        throw std::runtime_error("Child timed out");
    }
    DWORD code{};
    const auto ok = GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    require(ok != FALSE, "GetExitCodeProcess failed");
    return code;
}
void interruption(const fs::path& exe, const fs::path& root, const wchar_t* mode,
                  DWORD code, media::BatchGoal goal) {
    setup(root);
    const auto plan = cycle(root);
    require(child(exe, root, mode) == code, "Child missed requested checkpoint");
    require(media::inspect_batch_rename(journal(root)) ==
        (code == 80 ? media::BatchState::original : media::BatchState::staged_or_partial),
        "Interrupted batch state mismatch");
    media::recover_batch_rename(journal(root), goal);
    verify(root, plan, goal == media::BatchGoal::apply);
    media::recover_batch_rename(journal(root), goal);
    verify(root, plan, goal == media::BatchGoal::apply);
}
void conflicts(const fs::path& root) {
    setup(root);
    auto plan = cycle(root);
    write(plan.entries[0].staging, "unrelated");
    const auto external = hash(plan.entries[0].staging);
    must_fail([&] { media::execute_batch_rename(plan); });
    require(hash(plan.entries[0].staging) == external && !fs::exists(journal(root)),
            "Existing staging path was overwritten");
    fs::remove(plan.entries[0].staging);
    write(root / "a.jpg", "changed");
    must_fail([&] { media::execute_batch_rename(plan); });
    require(!fs::exists(journal(root)), "Stale plan created journal");
    require(!media::plan_batch_rename({{root / "a.jpg", "b.jpg"}}, journal(root)).valid(),
            "Unrelated target accepted");
    require(!media::plan_batch_rename({{root / "a.jpg", "new.jpg"},
        {root / "b.jpg", "NEW.jpg"}}, journal(root)).valid(), "Duplicate target accepted");
    require(!media::plan_batch_rename({{root / "a.jpg", "A.jpg"}}, journal(root)).valid(),
            "Unsupported case-only rename accepted");
    require(!media::plan_batch_rename({{root / "a.jpg", "x.png"}}, journal(root)).valid(),
            "Extension change accepted");
    std::stop_source stop;
    stop.request_stop();
    require(!media::plan_batch_rename({{root / "a.jpg", "new.jpg"}}, journal(root),
                                    stop.get_token()).valid(), "Cancelled preview succeeded");
}
void corrupt(const fs::path& exe, const fs::path& root) {
    setup(root);
    const auto plan = cycle(root);
    require(child(exe, root, L"stage") == 81, "Child missed staging checkpoint");
    write(root / "a.jpg", "unrelated occupant");
    const auto external = hash(root / "a.jpg");
    require(media::inspect_batch_rename(journal(root)) == media::BatchState::conflict,
            "Unexpected occupant ignored");
    must_fail([&] { media::recover_batch_rename(journal(root), media::BatchGoal::undo); });
    require(hash(root / "a.jpg") == external &&
            hash(plan.entries[0].staging) == plan.entries[0].fingerprint.sha256,
            "Recovery modified conflicting files");
    std::ofstream out(journal(root), std::ios::binary | std::ios::app);
    out << "trailing bytes";
    out.close();
    require(media::inspect_batch_rename(journal(root)) == media::BatchState::invalid_journal,
            "Corrupt batch accepted");
    must_fail([&] { media::recover_batch_rename(journal(root), media::BatchGoal::apply); });
}
#endif
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc == 3) {
            const auto plan = cycle(fs::path(argv[2]));
            const std::wstring mode(argv[1]);
            if (mode == L"intent") media::execute_batch_rename(plan, {}, stop_at_intent);
            else if (mode == L"stage") media::execute_batch_rename(plan, {}, stop_at_stage);
            else if (mode == L"publish") media::execute_batch_rename(plan, {}, stop_at_publish);
            else return 2;
            return 3;
        }
        Sandbox sandbox;
        const auto normal = sandbox.path / "normal";
        setup(normal);
        const auto plan = cycle(normal);
        media::execute_batch_rename(plan);
        verify(normal, plan, true);
        media::recover_batch_rename(journal(normal), media::BatchGoal::undo);
        verify(normal, plan, false);
        media::recover_batch_rename(journal(normal), media::BatchGoal::apply);
        verify(normal, plan, true);
        const auto exe = fs::absolute(argv[0]);
        interruption(exe, sandbox.path / "intent", L"intent", 80, media::BatchGoal::apply);
        interruption(exe, sandbox.path / "stage-apply", L"stage", 81, media::BatchGoal::apply);
        interruption(exe, sandbox.path / "stage-undo", L"stage", 81, media::BatchGoal::undo);
        interruption(exe, sandbox.path / "publish-apply", L"publish", 82, media::BatchGoal::apply);
        interruption(exe, sandbox.path / "publish-undo", L"publish", 82, media::BatchGoal::undo);
        conflicts(sandbox.path / "conflicts");
        corrupt(exe, sandbox.path / "corrupt");
        std::cout << "Batch rename recovery tests passed.\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
#else
int main() {
    try {
        require(!media::plan_batch_rename({}, {}).valid(), "Unsupported platform accepted preview");
        must_fail([] { media::execute_batch_rename({}); });
        must_fail([] { media::recover_batch_rename({}, media::BatchGoal::undo); });
        require(media::inspect_batch_rename({}) == media::BatchState::invalid_journal,
                "Unsupported platform accepted inspection");
        std::cout << "Batch rename fails closed on unsupported platforms.\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
#endif
