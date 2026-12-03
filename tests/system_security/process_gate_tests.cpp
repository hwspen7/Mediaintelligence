#include "system_security/mutation_gate.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
#ifdef _WIN32
DWORD child(const std::filesystem::path& exe, const wchar_t* mode) {
    std::wstring command = L"\"" + exe.native() + L"\" " + mode;
    STARTUPINFOW info{};
    info.cb = sizeof(info);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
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
    const auto success = GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    require(success != FALSE, "GetExitCodeProcess failed");
    return code;
}
#endif
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc == 2) {
            try {
                const media::NativeMutationGuard guard;
                if (std::wstring(argv[1]) == L"exit-held") std::_Exit(81);
                return 0;
            } catch (const std::exception&) { return 73; }
        }
        const auto exe = std::filesystem::absolute(argv[0]);
        {
            const media::NativeMutationGuard guard;
            require(child(exe, L"try") == 73, "Cross-process mutation admitted");
        }
        require(child(exe, L"try") == 0, "Released mutation gate remained locked");
        // Keep an observer handle open so the abandoned kernel object survives
        // child exit; this exercises the WAIT_ABANDONED acquisition path.
        const auto observer = CreateMutexW(nullptr, FALSE,
            L"Global\\MediaIntelligence.NativeMutation.613bcb80-2e5b-4fb2-90c7-16bbfb45be16");
        require(observer != nullptr, "Open mutex observer failed");
        const auto exited = child(exe, L"exit-held");
        if (exited != 81) {
            CloseHandle(observer);
            throw std::runtime_error("Child did not exit while holding gate");
        }
        {
            const media::NativeMutationGuard guard;
            CloseHandle(observer);
            require(child(exe, L"try") == 73, "Mutation gate not reacquired");
        }
        std::cout << "Cross-process mutation exclusion and exit recovery passed.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
#else
int main() {
    try {
        const media::NativeMutationGuard guard;
        bool rejected = false;
        try { const media::NativeMutationGuard competing; }
        catch (const std::runtime_error&) { rejected = true; }
        require(rejected, "Native guard must reject process-local recursion");
        std::cout << "Process-local mutation guard passed.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
#endif
