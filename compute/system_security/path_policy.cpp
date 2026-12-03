#include "system_security/path_policy.hpp"
#include "file_transactions/rename_plan.hpp"
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;
namespace media {
namespace {
void validate_parts(const fs::path& path) {
    using Char = fs::path::value_type;
    if (path.empty() || path.native().find(Char{}) != fs::path::string_type::npos)
        throw std::runtime_error("Empty path or embedded NUL");
    for (const auto& part : path.relative_path()) {
        if (part == "..") throw std::runtime_error("Parent traversal is not supported");
#ifdef _WIN32
        if (part.empty() || part == ".") continue;
        if (!valid_windows_filename(part)) throw std::runtime_error("Invalid Windows path component");
#endif
    }
}
void check_directory(const fs::path& path) {
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(win32_file_path(path).c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Inspect directory");
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Directory chain contains a link or non-directory");
#else
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (ec) throw std::system_error(ec, "Inspect directory");
    if (fs::is_symlink(status) || !fs::is_directory(status))
        throw std::runtime_error("Directory chain contains a link or non-directory");
#endif
}
}
fs::path checked_absolute_path(const fs::path& input) {
    validate_parts(input);
#ifdef _WIN32
    if (input.has_root_name() && !input.has_root_directory())
        throw std::runtime_error("Drive-relative paths are not supported");
    if (input.has_root_directory() && !input.has_root_name())
        throw std::runtime_error("Drive-ambiguous paths are not supported");
#endif
    auto path = fs::absolute(input);
    validate_parts(path);
#ifdef _WIN32
    const auto drive = path.root_name().native();
    if (drive.size() != 2 || drive[1] != L':' ||
        !((drive[0] >= L'A' && drive[0] <= L'Z') || (drive[0] >= L'a' && drive[0] <= L'z')) ||
        !path.has_root_directory())
        throw std::runtime_error("Only ordinary local drive paths are supported");
#endif
    path = path.lexically_normal();
    if (!path.has_filename() && path != path.root_path()) path = path.parent_path();
    return path;
}
#ifdef _WIN32
std::wstring win32_file_path(const fs::path& input) {
    auto path=checked_absolute_path(input);
    path.make_preferred();
    const auto& native=path.native();
    if(native.size()>32760)throw std::invalid_argument("Windows filesystem path exceeds extended limit");
    return L"\\\\?\\"+native;
}
#endif
void require_real_directory_chain(const fs::path& directory) {
    const auto path = checked_absolute_path(directory);
    auto current = path.root_path();
    check_directory(current);
    for (const auto& part : path.relative_path()) {
        current /= part;
        check_directory(current);
    }
}
}
