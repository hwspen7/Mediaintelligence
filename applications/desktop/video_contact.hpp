#pragma once
#include <QJsonDocument>
#include <QJsonArray>
#include <QImage>
#include <QVector>

namespace video_contact {
struct Frame {int sample{},time_ms{};QImage image;};
struct Page {QVector<Frame> frames;bool more{};};
inline bool parse(const QByteArray& bytes,const QString& expected,int first,Page& page){
    page={};
    if(bytes.size()>100000||first<0||first>65524)return false;
    QJsonParseError error{};
    const auto doc=QJsonDocument::fromJson(bytes,&error);
    if(error.error!=QJsonParseError::NoError||!doc.isObject())return false;
    const auto data=doc.object();
    if(!data.value("review_only").toBool()||data.value("period_ms").toInt()!=1000||
        data.value("first").toInt(-1)!=first||data.value("source_sha256").toString()!=expected||
        data.value("width").toInt()!=32||data.value("height").toInt()!=32||!data.value("more").isBool())return false;
    const auto rows=data.value("frames").toArray();
    if(rows.isEmpty()||rows.size()>12||first+rows.size()>65536)return false;
    int previous=-1;
    for(qsizetype i=0;i<rows.size();++i){
        const auto item=rows[i].toObject();
        const auto time=item.value("time_ms").toInt(-1);
        const auto hex=item.value("rgb_hex").toString().toLatin1();
        if(item.value("sample").toInt(-1)!=first+i||time<0||time<=previous||hex.size()!=32*32*6)return false;
        for(const char c:hex)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
        const auto rgb=QByteArray::fromHex(hex);
        if(rgb.size()!=32*32*3)return false;
        page.frames.push_back({first+static_cast<int>(i),time,
            QImage(reinterpret_cast<const uchar*>(rgb.constData()),32,32,32*3,QImage::Format_RGB888).copy()});
        previous=time;
    }
    page.more=data.value("more").toBool();
    return true;
}
}
