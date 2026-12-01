#pragma once
#include "media/file_reader.hpp"

namespace media {
struct CachedFingerprint {
    Fingerprint fingerprint;
    bool hit{};
};

// App-owned local database only. A cache hit is a candidate-generation hint,
// never authorization to mutate a file. The caller must still verify equality.
class FingerprintCache {
public:
    explicit FingerprintCache(const std::filesystem::path& database);
    ~FingerprintCache();
    FingerprintCache(const FingerprintCache&) = delete;
    FingerprintCache& operator=(const FingerprintCache&) = delete;
    [[nodiscard]] CachedFingerprint get(const std::filesystem::path& path,
                                        std::stop_token stop = {});
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
