#include "system_security/journal_protection.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
template<class F> void rejects(F task) {
    bool rejected = false;
    try { task(); } catch (const std::exception&) { rejected = true; }
    require(rejected, "Invalid protected journal accepted");
}
}
int main() {
    try {
        const auto path = std::filesystem::current_path() / "operation.media-batch";
        const std::string original = "MEDIA_BATCH_INTENT\nconfidential source path\n";
#ifdef _WIN32
        const auto sealed = media::protect_journal(path, original);
        require(sealed.find(original) == std::string::npos, "Plaintext exposed");
        require(media::unprotect_journal(path, sealed) == original, "Round trip failed");
        rejects([&] { static_cast<void>(media::unprotect_journal(path, original)); });
        rejects([&] { static_cast<void>(media::unprotect_journal(path.parent_path() /
            "different.media-batch", sealed)); });
        for (const auto index : {sealed.size()/2, sealed.size()-1}) {
            auto changed = sealed;
            changed[index] = static_cast<char>(changed[index] ^ 0x40);
            rejects([&] { static_cast<void>(media::unprotect_journal(path, changed)); });
        }
        rejects([&] { static_cast<void>(media::unprotect_journal(path, sealed + "trailing")); });
        rejects([&] { static_cast<void>(media::unprotect_journal(path, sealed.substr(0, sealed.size()-1))); });
        rejects([&] { static_cast<void>(media::protect_journal(path, "")); });
        rejects([&] { static_cast<void>(media::protect_journal(path,
            std::string(media::journal_plaintext_limit + 1, 'x'))); });
        const std::string large(media::journal_plaintext_limit, 'x');
        require(media::unprotect_journal(path, media::protect_journal(path, large)) == large,
                "Maximum-size round trip failed");
#else
        rejects([&] { static_cast<void>(media::protect_journal(path, original)); });
        rejects([&] { static_cast<void>(media::unprotect_journal(path, original)); });
#endif
        std::cout << "Journal protection tests passed.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
