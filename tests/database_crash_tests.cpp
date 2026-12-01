#include "media/fingerprint_cache.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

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
                ("media-db-crash-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(p)) { path = std::move(p); return; }
        }
        throw std::runtime_error("Cannot create database crash fixture");
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary);
    out << text;
    out.close();
    require(static_cast<bool>(out), "Fixture write failed");
}
void compare(const media::MediaSnapshot& a, const media::MediaSnapshot& b) {
    require(a.exists && b.exists && a.generation == b.generation &&
            a.files.size() == b.files.size(), "Crash changed index generation or count");
    for (std::size_t i = 0; i < a.files.size(); ++i) {
        const auto& x = a.files[i];
        const auto& y = b.files[i];
        require(x.file.path == y.file.path && x.file.kind == y.file.kind &&
                x.file.size == y.file.size && x.identity_key == y.identity_key,
                "Crash changed committed index row");
    }
}
int run_child(const fs::path& sandbox, bool committed) {
    media::FingerprintCache cache(sandbox / "index.sqlite");
    std::size_t staged = 0;
    const auto result = cache.refresh_inventory(sandbox / "library", {},
        [&](const media::MediaFile&) {
            if (++staged == 257 && !committed) std::_Exit(86);
        });
    if (committed && result.published && staged >= 257) std::_Exit(87);
    return 3;
}
#ifdef _WIN32
unsigned child(const fs::path& exe, const fs::path& root, bool committed) {
    std::wstring command = L"\"" + exe.native() + L"\" " +
        (committed ? L"committed" : L"uncommitted") + L" \"" + root.native() + L"\"";
    STARTUPINFOW info{};
    info.cb = sizeof(info);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &info, &process))
        throw std::runtime_error("CreateProcess failed");
    CloseHandle(process.hThread);
    if (WaitForSingleObject(process.hProcess, 30000) != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, 99);
        WaitForSingleObject(process.hProcess, INFINITE);
        CloseHandle(process.hProcess);
        throw std::runtime_error("Crash fixture child timed out");
    }
    DWORD code{};
    const auto success = GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    require(success != FALSE, "GetExitCodeProcess failed");
    return code;
}
#else
unsigned child(const fs::path& exe, const fs::path& root, bool committed) {
    const auto program = exe.string(), directory = root.string();
    const char* mode = committed ? "committed" : "uncommitted";
    const auto pid = fork();
    if (pid < 0) throw std::runtime_error("fork failed");
    if (pid == 0) {
        execl(program.c_str(), program.c_str(), mode, directory.c_str(), static_cast<char*>(nullptr));
        std::_Exit(127);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    int status{};
    for (;;) {
        const auto result = waitpid(pid, &status, WNOHANG);
        if (result == pid) break;
        if (result < 0 && errno != EINTR) throw std::runtime_error("waitpid failed");
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            throw std::runtime_error("Crash fixture child timed out");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(WIFEXITED(status), "Child exited unexpectedly");
    return static_cast<unsigned>(WEXITSTATUS(status));
}
#endif
int run(const fs::path& exe) {
    Sandbox sandbox;
    const auto root = sandbox.path / "library";
    const auto db = sandbox.path / "index.sqlite";
    fs::create_directory(root);
    for (int i = 0; i < 512; ++i) write(root / (std::to_string(i) + ".jpg"), "original");
    media::MediaSnapshot original;
    {
        media::FingerprintCache cache(db);
        require(cache.refresh_inventory(root).published, "Initial publication failed");
        original = cache.inventory_snapshot(root);
        require(original.files.size() == 512, "Initial snapshot mismatch");
    }
    for (int i = 0; i < 128; ++i) fs::remove(root / (std::to_string(i) + ".jpg"));
    for (int i = 128; i < 256; ++i) write(root / (std::to_string(i) + ".jpg"), "changed bytes");
    for (int i = 0; i < 256; ++i) write(root / ("new-" + std::to_string(i) + ".png"), "new");
    require(child(exe, sandbox.path, false) == 86, "Child missed uncommitted crash checkpoint");
    {
        media::FingerprintCache cache(db);
        compare(original, cache.inventory_snapshot(root));
    }
    require(child(exe, sandbox.path, true) == 87, "Child missed committed crash checkpoint");
    {
        media::FingerprintCache cache(db);
        const auto after = cache.inventory_snapshot(root);
        require(after.exists && after.generation == original.generation + 1 &&
                after.files.size() == 640, "Committed generation did not survive process exit");
        const auto stable = cache.refresh_inventory(root);
        require(stable.published && stable.added == 0 && stable.changed == 0 &&
                stable.removed == 0 && stable.unchanged == 640,
                "Database did not recover to a consistent state");
    }
    std::cout << "Database crash atomicity and committed durability tests passed.\n";
    return 0;
}
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc == 3) return run_child(fs::path(argv[2]), std::wstring(argv[1]) == L"committed");
        return run(fs::absolute(argv[0]));
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
#else
int main(int argc, char** argv) {
    try {
        if (argc == 3) return run_child(fs::path(argv[2]), std::string(argv[1]) == "committed");
        return run(fs::absolute(argv[0]));
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
#endif
