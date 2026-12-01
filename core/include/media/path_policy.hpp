#pragma once
#include <filesystem>

namespace media {
// Conservative local path policy. Validation is not an atomic security boundary.
[[nodiscard]] std::filesystem::path checked_absolute_path(const std::filesystem::path& input);
void require_real_directory_chain(const std::filesystem::path& directory);
}
