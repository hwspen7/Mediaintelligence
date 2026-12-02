#pragma once
#include <filesystem>

namespace media {
// Conservative local path policy. Validation is not an atomic security boundary.
[[nodiscard]] std::filesystem::path checked_absolute_path(const std::filesystem::path& input);
#ifdef _WIN32
// Use only at Win32 filesystem API boundaries, after ordinary local-drive
// validation. Do not expose extended paths to callers or weaken path policy.
[[nodiscard]] std::wstring win32_file_path(const std::filesystem::path& input);
#endif
void require_real_directory_chain(const std::filesystem::path& directory);
}
