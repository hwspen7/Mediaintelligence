#pragma once
#include <QJsonArray>
#include <QtGlobal>

namespace library_disk_paging {
inline constexpr int page_size=6;
inline int page_count(int count){return qMax(1,(count+page_size-1)/page_size);}
inline int clamp(int page,int count){return qBound(0,page,page_count(count)-1);}
inline QJsonArray slice(const QJsonArray& disks,int page){
    const int count=static_cast<int>(disks.size());
    const int first=clamp(page,count)*page_size;
    const int end=qMin(count,first+page_size);
    QJsonArray result;for(int i=first;i<end;++i)result.append(disks.at(i));
    return result;
}
}
