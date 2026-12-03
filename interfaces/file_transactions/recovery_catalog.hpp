#pragma once
#include "storage_engine/inventory.hpp"

namespace media {
enum class JournalKind { rename, batch, transfer };
enum class JournalStatus {
    original, partial, applied, matching_copy, conflict, invalid, unsupported
};
struct JournalRecord {
    std::filesystem::path path;
    JournalKind kind;
    JournalStatus status;
};
using JournalVisitor = std::function<bool(const JournalRecord&)>;

// Read-only discovery of journal candidates within explicitly selected roots.
// The visitor is called synchronously; no journal is replayed, removed or trusted
// as authorization to mutate files. The scan summary counts all regular files.
[[nodiscard]] ScanSummary discover_journals(const std::filesystem::path& root,
    const JournalVisitor& visitor, std::stop_token stop = {});
}
