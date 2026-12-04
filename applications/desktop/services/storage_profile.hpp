#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

// Metadata-only aggregates. No file names, file paths, or media content.
namespace storage_profile {
using u64=std::uint64_t;
inline constexpr u64 limit=static_cast<u64>(std::numeric_limits<std::int64_t>::max());
inline constexpr u64 day=86400ull*10000000ull;
inline constexpr std::size_t age_count=7;
inline constexpr std::array<u64,5> age_thresholds{day*7,day*30,day*90,day*365,day*1095};
constexpr std::size_t age_band(u64 modified,u64 reference) noexcept {
    if(!modified||!reference||modified>reference)return 6;
    const auto age=reference-modified;
    std::size_t i=0;while(i<age_thresholds.size()&&age>=age_thresholds[i])++i;
    return i;
}
struct Count {
    u64 files{},bytes{};
    constexpr bool can_merge(const Count& v) const noexcept {
        return files<=limit&&bytes<=limit&&v.files<=limit-files&&v.bytes<=limit-bytes;
    }
    constexpr bool merge(const Count& v) noexcept {
        if(!can_merge(v))return false;
        files+=v.files;bytes+=v.bytes;return true;
    }
    constexpr bool operator==(const Count&)const noexcept=default;
};
template<std::size_t N> struct Profile {
    std::array<Count,N> formats{};
    std::array<std::array<Count,age_count>,3> ages{};
    constexpr bool add(std::size_t format,std::size_t family,u64 size,u64 modified,u64 reference) noexcept {
        if(format>=N||family>=3)return false;
        const Count entry{1,size};auto& a=formats[format];auto& b=ages[family][age_band(modified,reference)];
        if(!a.can_merge(entry)||!b.can_merge(entry))return false;
        a.merge(entry);b.merge(entry);return true;
    }
    constexpr bool merge(const Profile& v) noexcept {
        for(std::size_t i=0;i<N;++i)if(!formats[i].can_merge(v.formats[i]))return false;
        for(std::size_t i=0;i<3;++i)for(std::size_t j=0;j<age_count;++j)if(!ages[i][j].can_merge(v.ages[i][j]))return false;
        for(std::size_t i=0;i<N;++i)formats[i].merge(v.formats[i]);
        for(std::size_t i=0;i<3;++i)for(std::size_t j=0;j<age_count;++j)ages[i][j].merge(v.ages[i][j]);
        return true;
    }
    constexpr bool operator==(const Profile&)const noexcept=default;
};
}
