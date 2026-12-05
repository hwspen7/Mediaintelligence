#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <array>
#include <algorithm>
#include <limits>
#include <map>
#include <utility>

namespace home_inventory_qt {
// Aggregates only; no individual names, identities, or file contents retained.
using U=quint64;
inline constexpr U day_ticks=864000000000ull;
inline constexpr U ceiling=static_cast<U>(std::numeric_limits<qint64>::max());
inline constexpr std::size_t days=365;
struct Daily { U files{},bytes{}; std::array<U,3> families{}; };
struct Inventory{
    std::map<U,Daily> dated;
    bool dated_complete=true;
    U reference_day{},files{},allocation_files{},logical{},allocated{},attribute_files{};
    std::array<U,days> calendar{};
    std::array<U,7> depth{},density{};
    std::array<U,4> attributes{};
    std::array<U,3> exceptions{};
    bool add(unsigned level,U size,U modified,U reference,qint64 allocation,quint32 flags,bool known,unsigned family){
        if(files>=2000000||!reference||family<1||family>3)return false;
        reference_day=reference/day_ticks;
        ++files;++depth[std::min<std::size_t>(level,depth.size()-1)];
        if(!size)++exceptions[0];
        if(!modified)++exceptions[1];else if(modified>reference)++exceptions[2];
        else {const U date=modified/day_ticks,age=reference_day-date;if(age<days)++calendar[static_cast<std::size_t>(age)];
            auto& d=dated[date];if(size>ceiling-d.bytes)return false;++d.files;d.bytes+=size;++d.families[family-1];}
        if(allocation>=0){
            const auto physical=static_cast<U>(allocation);
            if(size>ceiling-logical||physical>ceiling-allocated)return false;
            ++allocation_files;logical+=size;allocated+=physical;
        }
        if(known){
            ++attribute_files;
            constexpr std::array<quint32,4> masks{0x1u,0x800u,0x200u,0x4000u};
            for(std::size_t i=0;i<masks.size();++i)if(flags&masks[i])++attributes[i];
        }
        return true;
    }
    void folder(U count){
        if(!count)return;
        const std::size_t index=count==1?0:count<=10?1:count<=50?2:count<=100?3:count<=500?4:count<=1000?5:6;
        ++density[index];
    }
    bool merge(const Inventory& other){
        if(reference_day&&reference_day!=other.reference_day)return false;
        if(files>2000000-other.files||other.logical>ceiling-logical||other.allocated>ceiling-allocated)return false;
        reference_day=other.reference_day;files+=other.files;allocation_files+=other.allocation_files;logical+=other.logical;allocated+=other.allocated;attribute_files+=other.attribute_files;
        const auto sum=[](auto& a,const auto& b){for(std::size_t i=0;i<a.size();++i)a[i]+=b[i];};
        dated_complete=dated_complete&&other.dated_complete;
        for(const auto& [day,d]:other.dated){auto& target=dated[day];if(d.bytes>ceiling-target.bytes)return false;target.files+=d.files;target.bytes+=d.bytes;sum(target.families,d.families);}
        sum(calendar,other.calendar);sum(depth,other.depth);sum(density,other.density);sum(attributes,other.attributes);sum(exceptions,other.exceptions);return true;
    }
};
template<std::size_t N> QJsonArray array(const std::array<U,N>& values){
    QJsonArray result;for(const auto value:values)result.append(static_cast<qint64>(value));return result;
}
inline QJsonObject json(const Inventory& x){
    QJsonArray dates;
    if(x.dated_complete)for(const auto& [day,d]:x.dated)dates.append(QJsonArray{static_cast<qint64>(day),static_cast<qint64>(d.files),static_cast<qint64>(d.bytes),static_cast<qint64>(d.families[0]),static_cast<qint64>(d.families[1]),static_cast<qint64>(d.families[2])});
    QJsonObject result{{"day",static_cast<qint64>(x.reference_day)},{"files",static_cast<qint64>(x.files)},
        {"allocation_files",static_cast<qint64>(x.allocation_files)},{"logical",static_cast<qint64>(x.logical)},
        {"allocated",static_cast<qint64>(x.allocated)},{"attribute_files",static_cast<qint64>(x.attribute_files)},
        {"calendar",array(x.calendar)},{"depth",array(x.depth)},{"density",array(x.density)},{"attributes",array(x.attributes)},{"exceptions",array(x.exceptions)}};
    if(x.dated_complete)result.insert("dated_calendar",dates);return result;
}
template<std::size_t N> bool read_array(const QJsonObject& row,const char* key,std::array<U,N>& values,U bound){
    const auto a=row.value(QLatin1String(key)).toArray();if(a.size()!=static_cast<qsizetype>(N))return false;
    for(std::size_t i=0;i<N;++i){const auto v=a[static_cast<qsizetype>(i)].toInteger(-1);if(v<0||static_cast<U>(v)>bound)return false;values[i]=static_cast<U>(v);}return true;
}
template<std::size_t N> U sum(const std::array<U,N>& a){U n=0;for(auto v:a)n+=v;return n;}
inline bool parse(const QJsonObject& root,Inventory& out){
    const auto row=root.value("inventory").toObject();Inventory x;
    const auto types=root.value("types").toArray();if(types.size()!=3)return false;
    U count=0,bytes=0;
    for(const auto& value:types){const auto type=value.toObject();const auto n=type.value("files").toInteger(-1),b=type.value("bytes").toInteger(-1);
        if(n<0||n>2000000||b<0||static_cast<U>(b)>ceiling-bytes)return false;count+=static_cast<U>(n);bytes+=static_cast<U>(b);}
    const auto read=[&](const char* key,U& destination,U bound){const auto v=row.value(QLatin1String(key)).toInteger(-1);if(v<0||static_cast<U>(v)>bound)return false;destination=static_cast<U>(v);return true;};
    if(count>2000000||!read("day",x.reference_day,4000000)||!x.reference_day||!read("files",x.files,count)||x.files!=count||
        !read("allocation_files",x.allocation_files,count)||!read("logical",x.logical,bytes)||!read("allocated",x.allocated,ceiling)||
        !read("attribute_files",x.attribute_files,count)||(!x.allocation_files&&(x.logical||x.allocated))||
        !read_array(row,"calendar",x.calendar,count)||!read_array(row,"depth",x.depth,count)||!read_array(row,"density",x.density,count)||
        !read_array(row,"attributes",x.attributes,x.attribute_files)||!read_array(row,"exceptions",x.exceptions,count)||
        sum(x.depth)!=count||sum(x.density)>count||sum(x.calendar)>count||x.exceptions[1]+x.exceptions[2]>count-sum(x.calendar))return false;
    constexpr std::array<U,7> low{1,2,11,51,101,501,1001};
    U minimum=0;for(std::size_t i=0;i<low.size();++i)minimum+=low[i]*x.density[i];if(minimum>count)return false;
    x.dated_complete=row.contains("dated_calendar");
    if(x.dated_complete){
        if(!row.value("dated_calendar").isArray())return false;
        const auto dates=row.value("dated_calendar").toArray();U dated_count=0,dated_bytes=0;
        std::array<U,days> recent{};std::array<U,3> family_totals{};
        for(const auto& value:dates){const auto d=value.toArray();if(d.size()!=6)return false;
            const auto day=d[0].toInteger(-1),n=d[1].toInteger(-1),b=d[2].toInteger(-1);
            if(day<0||static_cast<U>(day)>x.reference_day||n<=0||static_cast<U>(n)>count-dated_count||b<0||static_cast<U>(b)>bytes-dated_bytes||x.dated.contains(static_cast<U>(day)))return false;
            Daily entry;entry.files=static_cast<U>(n);entry.bytes=static_cast<U>(b);
            for(std::size_t i=0;i<3;++i){const auto v=d[static_cast<qsizetype>(i+3)].toInteger(-1);if(v<0||v>n)return false;entry.families[i]=static_cast<U>(v);family_totals[i]+=static_cast<U>(v);}
            if(sum(entry.families)!=entry.files)return false;
            dated_count+=entry.files;dated_bytes+=entry.bytes;const U age=x.reference_day-static_cast<U>(day);if(age<days)recent[static_cast<std::size_t>(age)]=entry.files;
            x.dated.emplace(static_cast<U>(day),entry);
        }
        if(dated_count!=count-x.exceptions[1]-x.exceptions[2]||recent!=x.calendar)return false;
        for(std::size_t i=0;i<3;++i)if(family_totals[i]>static_cast<U>(types[static_cast<qsizetype>(i)].toObject().value("files").toInteger()))return false;
    }
    out=std::move(x);return true;
}
inline bool aggregate(const QJsonObject& report,Inventory& out){
    const auto roots=report.value("root_footprint").toObject();if(roots.isEmpty())return false;
    Inventory result;
    for(auto it=roots.begin();it!=roots.end();++it){Inventory item;if(!parse(it.value().toObject(),item)||!result.merge(item))return false;}
    out=result;return true;
}
}
