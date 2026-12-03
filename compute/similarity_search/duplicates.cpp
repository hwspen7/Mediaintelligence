#include "similarity_search/duplicates.hpp"
#include "execution_runtime/parallel.hpp"
#include "similarity_search/fingerprint_cache.hpp"
#include "execution_runtime/resource_budget.hpp"
#include "execution_runtime/io_scheduler.hpp"
#include <set>
#include <algorithm>
#include <map>
#include <optional>

namespace media {
DuplicateReport find_exact_duplicates(const Inventory& inventory, unsigned workers,
                                      std::stop_token stop, FingerprintCache* cache,
                                      ResourceBudget* buffer_budget, IoScheduler* io_scheduler,
                                      CandidateCachePolicy cache_policy) {
    if(cache_policy!=CandidateCachePolicy::verify&&cache_policy!=CandidateCachePolicy::performance_hint)
        throw std::invalid_argument("Invalid candidate cache policy");
    DuplicateReport report;
    report.issues = inventory.issues;
    if (inventory.cancelled || stop.stop_requested()) {
        report.cancelled = true;
        return report;
    }
    if (!inventory.complete()) return report;
    auto& budget = buffer_budget ? *buffer_budget : shared_buffer_budget();
    auto& io = io_scheduler ? *io_scheduler : shared_io_scheduler();
    if (budget.capacity() < 2 * file_read_block_bytes) {
        report.issues.push_back({{}, "Buffer budget must accommodate two read blocks"});
        return report;
    }
    std::set<std::filesystem::path> paths;
    std::map<std::uintmax_t, std::vector<const MediaFile*>> by_size;
    for (const auto& file : inventory.files) {
        if (stop.stop_requested()) { report.cancelled = true; return report; }
        if (!paths.insert(file.path).second) {
            report.issues.push_back({file.path, "Repeated inventory path"});
            return report;
        }
        by_size[file.size].push_back(&file);
    }
    std::vector<const MediaFile*> candidates;
    for (const auto& [size, files] : by_size) {
        static_cast<void>(size);
        if (files.size() > 1) candidates.insert(candidates.end(), files.begin(), files.end());
    }
    struct Slot {
        std::optional<Fingerprint> value;
        bool cached{}, rehashed{};
        std::string error;
    };
    std::vector<Slot> slots(candidates.size());
    bool completed = false;
    try {
        completed = parallel_for(candidates.size(), workers, stop,
            [&](std::size_t index, std::stop_token token) {
                try {
                    const auto observed = [&] {
                        FileReader reader(candidates[index]->path);
                        return reader.identity();
                    }();
                    const std::array volumes{observed.volume};
                    if(!io_scheduler)refresh_shared_io_pressure();
                    auto io_lease = io.acquire(volumes, token);
                    auto lease = budget.acquire(file_read_block_bytes, token);
                    auto result = cache ? cache->get(candidates[index]->path, token,
                            cache_policy==CandidateCachePolicy::verify?CacheReadPolicy::verify_digest:CacheReadPolicy::hint_only) :
                            CachedFingerprint{fingerprint(candidates[index]->path, token), false, true};
                    auto value = std::move(result.fingerprint);
                    slots[index].cached = result.hit;
                    slots[index].rehashed = result.rehashed;
                    if (value.identity != observed)
                        throw std::runtime_error("File changed while waiting for I/O admission");
                    if (value.identity.size != candidates[index]->size)
                        throw std::runtime_error("File size differs from inventory");
                    slots[index].value = std::move(value);
                } catch (const Cancelled&) { throw; }
                catch (const std::exception& error) {
                    slots[index].error = error.what();
                }
            });
    } catch (const Cancelled&) {}
    catch(const std::exception& error){report.issues.push_back({{},error.what()});return report;}
    if (!completed || stop.stop_requested()) {
        report.cancelled = true;
        return report;
    }
    std::map<std::pair<std::uint64_t, std::string>, std::vector<VerifiedFile>> buckets;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        auto& slot = slots[i];
        if (!slot.value) {
            report.issues.push_back({candidates[i]->path, slot.error});
            continue;
        }
        if (slot.cached) {
            ++report.cache_hits;
            if(slot.rehashed)++report.verified_cache_hits;
        }
        else ++report.hashed_files;
        auto key = std::make_pair(slot.value->identity.size, slot.value->sha256);
        buckets[key].push_back({candidates[i]->path, std::move(*slot.value)});
    }
    for (auto& [key, files] : buckets) {
        static_cast<void>(key);
        if (files.size() < 2) continue;
        std::ranges::sort(files, {}, &VerifiedFile::path);
        std::vector<DuplicateGroup> partitions;
        std::set<std::pair<std::uint64_t, std::array<std::uint8_t, 16>>> seen_objects;
        try {
            for (auto& file : files) {
                if (stop.stop_requested()) throw Cancelled{};
                const auto& id = file.fingerprint.identity;
                if (!seen_objects.emplace(id.volume, id.object).second) {
                    ++report.hardlink_aliases;
                    continue;
                }
                bool matched = false;
                for (auto& group : partitions) {
                    const auto& representative = group.files.front();
                    const std::array volumes{representative.fingerprint.identity.volume, id.volume};
                    if(!io_scheduler)refresh_shared_io_pressure();
                    auto io_lease = io.acquire(volumes, stop);
                    auto lease = budget.acquire(2 * file_read_block_bytes, stop);
                    if (equal_contents(representative.path, representative.fingerprint.identity,
                                       file.path, file.fingerprint.identity, stop)) {
                        group.files.push_back(std::move(file));
                        matched = true;
                        break;
                    }
                }
                if (!matched) partitions.push_back({{std::move(file)}});
            }
            for (auto& group : partitions) {
                if (group.files.size() < 2) continue;
                for (const auto& file : group.files) {
                    FileReader current(file.path);
                    if (current.identity() != file.fingerprint.identity)
                        throw std::runtime_error("Duplicate candidate changed before publication");
                }
            }
            for (auto& group : partitions)
                if (group.files.size() > 1) report.groups.push_back(std::move(group));
        } catch (const Cancelled&) {
            report.cancelled = true;
            report.groups.clear();
            return report;
        } catch (const std::exception& error) {
            report.issues.push_back({{}, error.what()});
        }
    }
    if (stop.stop_requested()) {
        report.cancelled = true;
        report.groups.clear();
    }
    if (!report.complete()) report.groups.clear();
    std::ranges::sort(report.groups, [](const auto& a, const auto& b) {
        return a.files.front().path < b.files.front().path;
    });
    return report;
}
}
