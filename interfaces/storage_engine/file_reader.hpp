#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace media {
inline constexpr std::size_t file_read_block_bytes = 256 * 1024;
struct FileIdentity {
    std::uint64_t volume{};
    std::array<std::uint8_t, 16> object{};
    std::uint64_t size{};
    std::int64_t modified{};
    std::int64_t modified_fraction{};
    std::int64_t changed{};
    std::int64_t changed_fraction{};
    bool operator==(const FileIdentity&) const = default;
    [[nodiscard]] bool same_object(const FileIdentity& other) const noexcept {
        return volume == other.volume && object == other.object;
    }
};

class Cancelled final : public std::exception {
public:
    const char* what() const noexcept override { return "Operation cancelled"; }
};

struct MetadataItem {
    std::string name;
    std::uint64_t size{};
    // Empty for named NTFS streams: only their names and lengths are observed.
    std::string digest;
    bool operator==(const MetadataItem&) const = default;
};
struct FileMetadata {
    std::uint32_t attributes_or_mode{};
    std::uint64_t links{};
    std::int64_t created{};
    std::string access_policy_digest;
    std::vector<MetadataItem> auxiliary;
    bool operator==(const FileMetadata&) const = default;
};

// Owns a read-only OS handle. No copy, write or delete access is requested.
class FileReader {
public:
    explicit FileReader(const std::filesystem::path& path);
    ~FileReader();
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;
    [[nodiscard]] FileIdentity identity() const;
    // Windows owner/group/DACL and stream inventory; Linux owner/group/mode
    // and readable xattr value hashes. Excludes access time, SACL and NTFS EA.
    [[nodiscard]] FileMetadata metadata() const;
    std::size_t read(std::span<std::byte> buffer);
#ifdef _WIN32
    // Caller owns this additional, read-only inheritable handle. No path,
    // write/delete authority, or directory handles are transferred.
    [[nodiscard]] std::uintptr_t duplicate_worker_read_handle() const;
#endif
private:
#ifdef _WIN32
    friend class ReadOnlyMediaSnapshot;
    FileReader(const std::filesystem::path& path,bool allow_exfat_snapshot);
#endif
    struct State;
    std::unique_ptr<State> state_;
};

#ifdef _WIN32
// Explicit read-only staging. Legacy FAT identity never enters the index
// or mutation authorization. Original and staged bytes are locked.
class ReadOnlyMediaSnapshot {
public:
    static bool is_exfat(const std::filesystem::path& path);
    // Content-only observation under a locked source handle. No reusable file
    // identity is exposed; never use this evidence to authorize mutation.
    struct ContentEvidence { std::uint64_t size{}; std::string sha256; };
    [[nodiscard]] static ContentEvidence hash_source(const std::filesystem::path& source,std::stop_token stop={});
    ReadOnlyMediaSnapshot(const std::filesystem::path& source,const std::filesystem::path& workspace);
    ~ReadOnlyMediaSnapshot();
    ReadOnlyMediaSnapshot(const ReadOnlyMediaSnapshot&)=delete;
    ReadOnlyMediaSnapshot& operator=(const ReadOnlyMediaSnapshot&)=delete;
    [[nodiscard]] const std::filesystem::path& path() const noexcept{return file_;}
private:
    std::unique_ptr<FileReader> source_,staged_;
    std::filesystem::path directory_,file_;
    bool owns_directory_{},owns_file_{};
    void cleanup() noexcept;
};
#endif

[[nodiscard]] std::string sha256_bytes(std::span<std::byte> bytes);

struct Fingerprint {
    FileIdentity identity;
    std::string sha256;
};
[[nodiscard]] Fingerprint fingerprint(const std::filesystem::path& path,
                                      std::stop_token stop = {});
[[nodiscard]] bool equal_contents(const std::filesystem::path& first,
                                  const FileIdentity& first_identity,
                                  const std::filesystem::path& second,
                                  const FileIdentity& second_identity,
                                  std::stop_token stop = {});
}
