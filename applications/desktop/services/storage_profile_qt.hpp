#pragma once
#include "storage_profile.hpp"
#include "../../../interfaces/storage_engine/media_formats.hpp"
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace storage_profile_qt {
using Profile=storage_profile::Profile<media::media_formats.size()>;
using storage_profile::Count;
inline unsigned family(const media::FormatEntry& entry){
    return entry.family==media::FormatFamily::image?1u:entry.family==media::FormatFamily::video?2u:3u;
}
inline QString extension(std::size_t index){
    const auto ext=media::media_formats[index].extension;
    return QString::fromUtf8(reinterpret_cast<const char*>(ext.data()),static_cast<qsizetype>(ext.size()));
}
inline QJsonArray pair(const Count& value){return {static_cast<qint64>(value.files),static_cast<qint64>(value.bytes)};}
inline bool parse_pair(const QJsonValue& value,Count& out){
    const auto a=value.toArray();if(a.size()!=2)return false;
    const auto files=a[0].toInteger(-1),bytes=a[1].toInteger(-1);
    if(files<0||files>2000000||bytes<0||(!files&&bytes))return false;
    out={static_cast<std::uint64_t>(files),static_cast<std::uint64_t>(bytes)};return true;
}
inline QJsonObject json(const Profile& profile){
    QJsonArray formats,ages;
    for(std::size_t i=0;i<profile.formats.size();++i){
        const auto& v=profile.formats[i];if(v.files)formats.append(QJsonArray{extension(i),static_cast<qint64>(v.files),static_cast<qint64>(v.bytes)});
    }
    for(const auto& f:profile.ages){QJsonArray bins;for(const auto& v:f)bins.append(pair(v));ages.append(bins);}
    return {{"formats",formats},{"ages",ages}};
}
inline bool parse(const QJsonObject& report,Profile& out){
    const auto metadata=report.value("metadata_profile").toObject();
    const auto formats=metadata.value("formats").toArray(),ages=metadata.value("ages").toArray(),types=report.value("types").toArray();
    if(!metadata.value("formats").isArray()||formats.size()>static_cast<qsizetype>(media::media_formats.size())||ages.size()!=3||types.size()!=3)return false;
    Profile result;std::array<Count,3> totals{},age_totals{};
    for(const auto& v:formats){
        const auto row=v.toArray();if(row.size()!=3||!row[0].isString())return false;
        const auto ext=row[0].toString().toUtf8();
        const auto* entry=media::find_format(std::u8string_view(reinterpret_cast<const char8_t*>(ext.constData()),static_cast<std::size_t>(ext.size())));
        if(!entry)return false;
        const auto index=static_cast<std::size_t>(entry-media::media_formats.data());
        if(row[0].toString()!=extension(index)||result.formats[index].files||!parse_pair(QJsonArray{row[1],row[2]},result.formats[index])||!result.formats[index].files)return false;
        if(!totals[family(*entry)-1].merge(result.formats[index]))return false;
    }
    for(std::size_t i=0;i<3;++i){
        const auto bins=ages[static_cast<qsizetype>(i)].toArray();if(bins.size()!=static_cast<qsizetype>(storage_profile::age_count))return false;
        for(std::size_t j=0;j<storage_profile::age_count;++j){
            auto& count=result.ages[i][j];if(!parse_pair(bins[static_cast<qsizetype>(j)],count)||!age_totals[i].merge(count))return false;
        }
        Count expected;const auto type=types[static_cast<qsizetype>(i)].toObject();
        if(!parse_pair(QJsonArray{type.value("files"),type.value("bytes")},expected)||totals[i]!=expected||age_totals[i]!=expected)return false;
    }
    out=result;return true;
}
inline bool footprint_totals(const QJsonObject& report,const QJsonObject& roots){
    if(roots.size()>16)return false;
    const auto types=report.value("types").toArray();if(types.size()!=3)return false;
    std::array<Count,3> totals{};
    for(auto it=roots.begin();it!=roots.end();++it){
        if(it.key().size()<3||it.key().size()>1024)return false;
        const auto row=it.value().toObject();const auto families=row.value("types").toArray();
        if(families.size()!=3||!row.value("complete").isBool())return false;
        for(std::size_t i=0;i<3;++i){
            const auto type=families[static_cast<qsizetype>(i)].toObject();Count value;
            if(!parse_pair(QJsonArray{type.value("files"),type.value("bytes")},value)||!totals[i].merge(value))return false;
        }
    }
    for(std::size_t i=0;i<3;++i){
        const auto type=types[static_cast<qsizetype>(i)].toObject();Count expected;
        if(!parse_pair(QJsonArray{type.value("files"),type.value("bytes")},expected)||totals[i]!=expected)return false;
    }
    return true;
}
inline bool valid_footprints(const QJsonObject& report,const QStringList& approved){
    if(!report.value("root_footprint").isObject()||!report.value("volumes").isObject())return false;
    const auto roots=report.value("root_footprint").toObject(),volumes=report.value("volumes").toObject();
    if(!footprint_totals(report,roots))return false;
    QJsonObject combined;
    for(auto it=volumes.begin();it!=volumes.end();++it){
        const auto volume=it.value().toObject();if(!volume.value("root_footprint").isObject())return false;
        const auto local=volume.value("root_footprint").toObject();if(!footprint_totals(volume,local))return false;
        for(auto r=local.begin();r!=local.end();++r){
            if(combined.contains(r.key())||!approved.contains(r.key(),Qt::CaseInsensitive)||r.key().left(3).compare(it.key(),Qt::CaseInsensitive)!=0)return false;
            combined.insert(r.key(),r.value());
        }
    }
    return combined==roots;
}
inline bool valid_volumes(const QJsonObject& report){
    Profile total,combined;if(!parse(report,total)||!report.value("volumes").isObject())return false;
    const auto volumes=report.value("volumes").toObject();
    for(auto it=volumes.begin();it!=volumes.end();++it){Profile one;if(!parse(it.value().toObject(),one)||!combined.merge(one))return false;}
    return total==combined;
}
}
