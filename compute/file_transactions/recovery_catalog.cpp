#include "file_transactions/recovery_catalog.hpp"
#include "file_transactions/transaction.hpp"
#include "file_transactions/batch_rename.hpp"
#include "file_transactions/transfer.hpp"
#include <optional>
#include <stdexcept>

namespace media {
namespace {
std::optional<JournalKind> classify_journal(const std::filesystem::path& path) {
    auto extension = path.extension().u8string();
    for (auto& ch : extension)
        if (ch >= u8'A' && ch <= u8'Z') ch = static_cast<char8_t>(ch - u8'A' + u8'a');
    if (extension == u8".media-intent") return JournalKind::rename;
    if (extension == u8".media-batch") return JournalKind::batch;
    if (extension == u8".media-transfer") return JournalKind::transfer;
    return std::nullopt;
}
JournalStatus inspect(const std::filesystem::path& path, JournalKind kind) {
#ifdef _WIN32
    switch (kind) {
        case JournalKind::rename:
            switch (inspect_rename_journal(path)) {
                case RenameState::not_applied: return JournalStatus::original;
                case RenameState::applied: return JournalStatus::applied;
                case RenameState::conflict: return JournalStatus::conflict;
                case RenameState::invalid_journal: return JournalStatus::invalid;
            }
            break;
        case JournalKind::batch:
            switch (inspect_batch_rename(path)) {
                case BatchState::original: return JournalStatus::original;
                case BatchState::staged_or_partial: return JournalStatus::partial;
                case BatchState::applied: return JournalStatus::applied;
                case BatchState::conflict: return JournalStatus::conflict;
                case BatchState::invalid_journal: return JournalStatus::invalid;
            }
            break;
        case JournalKind::transfer:
            switch (inspect_transfer(path)) {
                case TransferState::original: return JournalStatus::original;
                case TransferState::staging_present: return JournalStatus::partial;
                case TransferState::matching_copy: return JournalStatus::matching_copy;
                case TransferState::relocated: return JournalStatus::applied;
                case TransferState::conflict: return JournalStatus::conflict;
                case TransferState::invalid_journal: return JournalStatus::invalid;
            }
            break;
    }
    return JournalStatus::invalid;
#else
    static_cast<void>(path);
    static_cast<void>(kind);
    return JournalStatus::unsupported;
#endif
}
}
ScanSummary discover_journals(const std::filesystem::path& root,
    const JournalVisitor& visitor, std::stop_token stop) {
    if (!visitor) throw std::invalid_argument("Journal visitor is required");
    return scan_stream(root, [&](const MediaFile& file) {
        if (stop.stop_requested()) return false;
        const auto kind = classify_journal(file.path);
        if (!kind) return true;
        const auto status = inspect(file.path, *kind);
        if (stop.stop_requested()) return false;
        return visitor({file.path, *kind, status});
    }, stop);
}
}
