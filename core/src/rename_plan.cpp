#include "media/rename_plan.hpp"
#include <algorithm>
#include <set>
#include <string_view>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;
namespace media {
namespace {
std::u16string lower_ascii(std::u16string value) {
    for (auto& c : value)
        if (c >= u'A' && c <= u'Z') c = static_cast<char16_t>(c - u'A' + u'a');
    return value;
}
struct PathLess {
    bool operator()(const fs::path& a, const fs::path& b) const {
#ifdef _WIN32
        const int order = CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
        if (order == 0) throw std::runtime_error("Unable to compare Windows paths");
        return order == CSTR_LESS_THAN;
#else
        return lower_ascii(a.u16string()) < lower_ascii(b.u16string());
#endif
    }
};
bool unsafe_parent(const fs::path& path) {
    for (auto current = path; !current.empty();) {
        std::error_code ec;
        const auto status = fs::symlink_status(current, ec);
        if (ec || fs::is_symlink(status) || !fs::is_directory(status)) return true;
#ifdef _WIN32
        const auto attr = GetFileAttributesW(current.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return true;
#endif
        const auto parent = current.parent_path();
        if (parent == current) break;
        current = parent;
    }
    return false;
}
}

bool valid_windows_filename(const fs::path& filename) {
    if (filename.empty() || filename.has_parent_path() || filename.has_root_path()) return false;
    const auto name = filename.u16string();
    if (name.empty() || name.size() > 255 || name.back() == u'.' || name.back() == u' ') return false;
    constexpr std::u16string_view invalid = u"<>:\"/\\|?*";
    for (const auto ch : name)
        if (ch < 32 || invalid.find(ch) != std::u16string_view::npos) return false;
    auto stem = lower_ascii(name.substr(0, name.find(u'.')));
    while (!stem.empty() && stem.back() == u' ') stem.pop_back();
    if (stem == u"con" || stem == u"prn" || stem == u"aux" || stem == u"nul" ||
        stem == u"conin$" || stem == u"conout$") return false;
    if (stem.size() == 4 && (stem.starts_with(u"com") || stem.starts_with(u"lpt"))) {
        const auto digit = stem.back();
        if ((digit >= u'1' && digit <= u'9') || digit == u'\u00b9' ||
            digit == u'\u00b2' || digit == u'\u00b3') return false;
    }
    return true;
}

RenamePlan plan_renames(const std::vector<RenameRequest>& requests) {
    RenamePlan plan;
    std::set<fs::path, PathLess> sources, targets;
    std::vector<FileIdentity> identities;
    for (const auto& request : requests) {
        try {
            if (!valid_windows_filename(request.filename))
                throw std::runtime_error("Invalid Windows filename");
            const auto source = fs::absolute(request.source).lexically_normal();
            const auto parent = source.parent_path();
            if (unsafe_parent(parent)) throw std::runtime_error("Unsafe or inaccessible parent");
            const auto destination = parent / request.filename;
            if (source.extension() != destination.extension())
                throw std::runtime_error("Changing file extensions is not supported");
            if (!sources.insert(source).second) throw std::runtime_error("Duplicate source path");
            if (!targets.insert(destination).second) throw std::runtime_error("Conflicting destination");
            FileReader reader(source);
            const auto id = reader.identity();
            if (std::ranges::any_of(identities, [&](const auto& other) { return id.same_object(other); }))
                throw std::runtime_error("Multiple requests refer to the same file");
            identities.push_back(id);
            if (source == destination) continue;
            std::error_code ec;
            fs::directory_iterator it(parent, ec), end;
            if (ec) throw std::system_error(ec, "Inspect destination directory");
            const PathLess less;
            while (it != end) {
                const auto existing = it->path();
                if (!less(existing, destination) && !less(destination, existing))
                    throw std::runtime_error("Destination already exists or differs only in case");
                it.increment(ec);
                if (ec) throw std::system_error(ec, "Inspect destination directory");
            }
            plan.entries.push_back({source, destination, id});
        } catch (const std::exception& error) {
            plan.issues.push_back({request.source, error.what()});
        }
    }
    if (!plan.valid()) plan.entries.clear();
    return plan;
}
}
