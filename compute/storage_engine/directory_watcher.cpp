#include "storage_engine/directory_watcher.hpp"
#include "system_security/path_policy.hpp"
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <array>
#endif

namespace media {
#ifdef _WIN32
namespace {
[[noreturn]] void os_failure(const char* message, DWORD error = GetLastError()) {
    throw std::system_error(static_cast<int>(error), std::system_category(), message);
}
struct Handle {
    HANDLE value = nullptr;
    explicit Handle(HANDLE h = nullptr) noexcept : value(h) {}
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
}
#endif
struct DirectoryWatcher::State {
#ifdef _WIN32
    Handle directory;
    Handle completed;
    OVERLAPPED operation{};
    std::array<DWORD, 8192> buffer{};
    bool pending{};
    bool broken{};
    ~State() {
        if (pending) {
            // The buffer and OVERLAPPED must outlive cancellation completion.
            static_cast<void>(CancelIoEx(directory.value, &operation));
            DWORD bytes{};
            static_cast<void>(GetOverlappedResult(directory.value, &operation, &bytes, TRUE));
        }
    }
    void arm() {
        if (pending) throw std::logic_error("Directory request already pending");
        if (!ResetEvent(completed.value)) os_failure("Reset watch event");
        operation = {};
        operation.hEvent = completed.value;
        constexpr DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
            FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE |
            FILE_NOTIFY_CHANGE_CREATION | FILE_NOTIFY_CHANGE_SECURITY;
        if (!ReadDirectoryChangesW(directory.value, buffer.data(), static_cast<DWORD>(sizeof(buffer)),
                                   TRUE, filter, nullptr, &operation, nullptr)) {
            const auto error = GetLastError();
            if (error != ERROR_IO_PENDING) os_failure("Arm directory watch", error);
        }
        pending = true;
    }
#endif
};
DirectoryWatcher::DirectoryWatcher(const std::filesystem::path& input)
    : state_(std::make_unique<State>()) {
#ifdef _WIN32
    const auto root = checked_absolute_path(input);
    require_real_directory_chain(root);
    if (GetDriveTypeW(root.root_path().c_str()) != DRIVE_FIXED)
        throw std::runtime_error("Directory watch requires a fixed local volume");
    state_->directory.value = CreateFileW(root.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OVERLAPPED, nullptr);
    if (state_->directory.value == INVALID_HANDLE_VALUE) os_failure("Open watched directory");
    FILE_BASIC_INFO info{};
    if (!GetFileInformationByHandleEx(state_->directory.value, FileBasicInfo, &info, sizeof(info)))
        os_failure("Inspect watched directory");
    if (!(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Unsafe watched directory");
    state_->completed.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!state_->completed.value) os_failure("Create watch event");
    state_->arm();
#else
    static_cast<void>(input);
    throw std::runtime_error("Native directory watch requires Windows");
#endif
}
DirectoryWatcher::~DirectoryWatcher() = default;
WatchResult DirectoryWatcher::wait(std::uint32_t timeout_ms, std::stop_token stop) {
#ifdef _WIN32
    if (stop.stop_requested()) return WatchResult::cancelled;
    if (state_->broken || !state_->pending)
        throw std::runtime_error("Watch is invalid; recreate and refresh the root");
    Handle cancelled(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!cancelled.value) os_failure("Create cancellation event");
    std::stop_callback callback(stop, [&] { static_cast<void>(SetEvent(cancelled.value)); });
    const HANDLE events[]{cancelled.value, state_->completed.value};
    const auto result = WaitForMultipleObjects(2, events, FALSE, timeout_ms);
    if (result == WAIT_OBJECT_0) return WatchResult::cancelled;
    if (result == WAIT_TIMEOUT) return WatchResult::timeout;
    if (result != WAIT_OBJECT_0 + 1) os_failure("Wait for directory change");
    DWORD bytes{};
    const auto success = GetOverlappedResult(state_->directory.value, &state_->operation, &bytes, FALSE);
    const auto error = success ? ERROR_SUCCESS : GetLastError();
    if (!success && error == ERROR_IO_INCOMPLETE) {
        // Never reuse an operation whose completion has not been observed.
        state_->broken = true;
        os_failure("Unexpected incomplete directory request", error);
    }
    state_->pending = false;
    if (!success && error != ERROR_NOTIFY_ENUM_DIR) {
        state_->broken = true;
        os_failure("Directory notification failed; refresh required", error);
    }
    const auto outcome = (!success || !bytes || bytes > sizeof(state_->buffer))
        ? WatchResult::rescan_required : WatchResult::changed;
    try { state_->arm(); }
    catch (...) {
        // The caller must not consider this watch live after a rearm failure.
        state_->broken = true;
        return WatchResult::rescan_required;
    }
    return outcome;
#else
    static_cast<void>(timeout_ms);
    static_cast<void>(stop);
    throw std::runtime_error("Native directory watch requires Windows");
#endif
}
}
