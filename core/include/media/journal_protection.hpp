#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace media {
// Windows user-scoped, path-bound DPAPI envelope. This protects against
// accidental corruption and principals without access to the user's DPAPI
// secrets, not arbitrary code running as that user. The exact normalized
// journal path must remain unchanged. Legacy plaintext is not accepted.
inline constexpr std::size_t journal_plaintext_limit = 4 * 1024 * 1024;
inline constexpr std::size_t journal_envelope_limit = journal_plaintext_limit + 65536;
[[nodiscard]] std::string protect_journal(const std::filesystem::path& journal,
    std::string_view plaintext);
[[nodiscard]] std::string unprotect_journal(const std::filesystem::path& journal,
    std::string_view envelope);
}
