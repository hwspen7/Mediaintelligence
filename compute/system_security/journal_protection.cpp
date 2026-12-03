#include "system_security/journal_protection.hpp"
#include "system_security/path_policy.hpp"
#include <cstdint>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dpapi.h>
#endif

namespace media {
#ifdef _WIN32
namespace {
constexpr std::string_view magic = "MEDIA_DPAPI_INTENT\n";
struct Output {
    DATA_BLOB blob{};
    ~Output() {
        if (blob.pbData) {
            SecureZeroMemory(blob.pbData, blob.cbData);
            LocalFree(blob.pbData);
        }
    }
};
DATA_BLOB input_blob(std::string& value) {
    return {static_cast<DWORD>(value.size()), reinterpret_cast<BYTE*>(value.data())};
}
std::string context(const std::filesystem::path& journal) {
    const auto path = checked_absolute_path(journal).u8string();
    std::string result = "MediaIntelligence journal path:";
    result.append(reinterpret_cast<const char*>(path.data()), path.size());
    if (result.size() > 65536) throw std::runtime_error("Journal path too long");
    return result;
}
void append_length(std::string& target, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        target.push_back(static_cast<char>((value >> (i * 8)) & 255u));
}
std::uint32_t length_at(std::string_view value, std::size_t offset) {
    std::uint32_t result{};
    for (unsigned i = 0; i < 4; ++i)
        result |= static_cast<std::uint32_t>(static_cast<unsigned char>(value[offset + i])) << (8 * i);
    return result;
}
[[noreturn]] void protection_error(const char* message) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), message);
}
}
#endif
std::string protect_journal(const std::filesystem::path& journal, std::string_view plaintext) {
#ifdef _WIN32
    if (plaintext.empty() || plaintext.size() > journal_plaintext_limit)
        throw std::runtime_error("Invalid journal plaintext size");
    auto entropy = context(journal);
    auto entropy_blob = input_blob(entropy);
    // Bind the original plaintext length inside the protected data as well.
    std::string input;
    append_length(input, static_cast<std::uint32_t>(plaintext.size()));
    input.append(plaintext);
    auto source = input_blob(input);
    Output output;
    if (!CryptProtectData(&source, L"MediaIntelligence transaction intent", &entropy_blob,
                          nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output.blob))
        protection_error("Protect transaction journal");
    const auto size = static_cast<std::size_t>(output.blob.cbData);
    if (!size || size > journal_envelope_limit - magic.size() - 4)
        throw std::runtime_error("Protected journal exceeds size limit");
    std::string result(magic);
    append_length(result, output.blob.cbData);
    result.append(reinterpret_cast<const char*>(output.blob.pbData), size);
    return result;
#else
    static_cast<void>(journal); static_cast<void>(plaintext);
    throw std::runtime_error("Protected transaction journals require Windows");
#endif
}
std::string unprotect_journal(const std::filesystem::path& journal, std::string_view envelope) {
#ifdef _WIN32
    if (envelope.size() <= magic.size() + 4 || envelope.size() > journal_envelope_limit ||
        !envelope.starts_with(magic))
        throw std::runtime_error("Invalid or legacy unprotected transaction journal");
    const auto size = length_at(envelope, magic.size());
    if (size != envelope.size() - magic.size() - 4)
        throw std::runtime_error("Protected journal length mismatch");
    std::string input(envelope.substr(magic.size() + 4));
    auto source = input_blob(input);
    auto entropy = context(journal);
    auto entropy_blob = input_blob(entropy);
    Output output;
    if (!CryptUnprotectData(&source, nullptr, &entropy_blob, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output.blob))
        protection_error("Unprotect transaction journal");
    if (output.blob.cbData <= 4 || output.blob.cbData > journal_plaintext_limit + 4)
        throw std::runtime_error("Invalid decrypted journal size");
    const std::string_view decoded(reinterpret_cast<const char*>(output.blob.pbData), output.blob.cbData);
    if (length_at(decoded, 0) != decoded.size() - 4)
        throw std::runtime_error("Decrypted journal length mismatch");
    return std::string(decoded.substr(4));
#else
    static_cast<void>(journal); static_cast<void>(envelope);
    throw std::runtime_error("Protected transaction journals require Windows");
#endif
}
}
