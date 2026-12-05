#pragma once
#include "quick_scan.hpp"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <algorithm>
#include <limits>

namespace dashboard_history_qt {
inline const QString history_key="quickScan/protectedDashboardHistory";
inline constexpr qsizetype maximum_points=60;
inline QString token(const QJsonObject& grant,const QJsonArray& devices,const QString& drive_filter={}){
    if(grant.value("generation").toString().isEmpty()||!grant.value("roots").isObject()||grant.value("roots").toObject().isEmpty())return {};
    const auto all_roots=grant.value("roots").toObject();QJsonObject roots;
    for(auto it=all_roots.begin();it!=all_roots.end();++it){
        if(!drive_filter.isEmpty()&&it.key().left(3).compare(drive_filter,Qt::CaseInsensitive)!=0)continue;
        bool nested=false;
#ifdef Q_OS_WIN
        for(auto other=all_roots.begin();other!=all_roots.end();++other)
            if(other.key().compare(it.key(),Qt::CaseInsensitive)!=0&&quick_scan::contains_path(other.key(),it.key())){nested=true;break;}
#endif
        if(!nested)roots.insert(it.key(),it.value());
    }
    if(roots.isEmpty())return {};
    QJsonObject identities;
    for(auto it=roots.begin();it!=roots.end();++it){
        if(it.key().size()<3)return {};
        const auto drive=it.key().left(3).toUpper();
        bool found=false;
        for(const auto& item:devices){
            const auto v=item.toObject();if(v.value("root").toString()!=drive)continue;
            const auto id=v.value("volume_id").toString();if(id.isEmpty()||found)return {};
#ifdef Q_OS_WIN
            if(quick_scan::identity_volume(it.value().toString())!=id||quick_scan::root_identity(it.key())!=it.value().toString())return {};
#else
            return {};
#endif
            identities.insert(drive,id);found=true;
        }
        if(!found)return {};
    }
    if(drive_filter.isEmpty())for(const auto& item:devices){
        const auto d=item.toObject();const auto id=d.value("volume_id").toString(),drive=d.value("root").toString();
        if(!id.isEmpty()&&!drive.isEmpty())identities.insert(drive,id+"|"+QString::number(d.value("capacity").toInteger()));
    }
    const QJsonObject scope{{"generation",grant.value("generation")},{"roots",roots},{"volumes",identities},{"drive",drive_filter}};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(scope).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}
inline bool valid_points(const QJsonArray& values){
    if(values.size()>maximum_points)return false;
    qint64 previous=0;
    for(const auto& item:values){
        const auto row=item.toArray();if(row.size()!=5)return false;
        const auto at=row[0].toInteger(-1),count=row[1].toInteger(-1),bytes=row[2].toInteger(-1),capacity=row[3].toInteger(-1),used=row[4].toInteger(-1);
        if(at<=previous||at>QDateTime::currentMSecsSinceEpoch()+1000||count<0||count>2000000||bytes<0||(!count&&bytes)||capacity<=0||used<0||used>capacity)return false;
        previous=at;
    }
    return true;
}
inline QJsonArray load(const QString& scope){
    if(scope.isEmpty())return {};
    auto settings=quick_scan_authority::preferences();settings.sync();
    if(settings.status()!=QSettings::NoError)return {};
    const auto encrypted=settings.value(history_key+"/"+scope).toByteArray();
    if(encrypted.isEmpty())return {};
    const auto plain=quick_scan_authority::protect(encrypted,false);
    const auto value=QJsonDocument::fromJson(plain).object();const auto points=value.value("points").toArray();
    if(value.value("schema").toInt()!=2||value.value("scope").toString()!=scope||!valid_points(points))return {};
    return points;
}
inline bool record(const QString& scope,const QJsonObject& report,const QJsonObject& grant,const QJsonArray& devices,const QString& drive_filter={}){
    if(scope.isEmpty()||scope!=token(grant,devices,drive_filter)||report.value("generation")!=grant.value("generation")||
        !quick_scan::valid_volume_distributions(report)||!storage_profile_qt::valid_volumes(report))return false;
    const auto selected=drive_filter.isEmpty()?report:report.value("volumes").toObject().value(drive_filter).toObject();
    if(!selected.value("complete").toBool())return false;
    const auto roots=grant.value("roots").toObject(),scanned=selected.value("root_footprint").toObject();
    for(auto it=roots.begin();it!=roots.end();++it){
        if(!drive_filter.isEmpty()&&it.key().left(3).compare(drive_filter,Qt::CaseInsensitive)!=0)continue;
        bool covered=false;
        for(auto root=scanned.begin();root!=scanned.end();++root){
#ifdef Q_OS_WIN
            if(quick_scan::contains_path(root.key(),it.key())&&root.value().toObject().value("complete").toBool()){covered=true;break;}
#endif
        }
        if(!covered)return false;
    }
    qint64 count=0,bytes=0,capacity=0,used=0;
    for(const auto& item:selected.value("types").toArray()){
        const auto v=item.toObject();const auto c=v.value("files").toInteger(-1),b=v.value("bytes").toInteger(-1);
        if(c<0||c>2000000-count||b<0||b>std::numeric_limits<qint64>::max()-bytes)return false;
        count+=c;bytes+=b;
    }
    QSet<QString> seen;
    for(const auto& item:devices){
        const auto d=item.toObject();const auto id=d.value("volume_id").toString();
        if(id.isEmpty()||seen.contains(id)||(!drive_filter.isEmpty()&&d.value("root").toString()!=drive_filter))continue;
        const auto c=d.value("capacity").toInteger(-1),f=d.value("free").toInteger(-1);
        if(c<=0||f<0||f>c||c>std::numeric_limits<qint64>::max()-capacity||c-f>std::numeric_limits<qint64>::max()-used)return false;
        seen.insert(id);capacity+=c;used+=c-f;
    }
    if(!capacity)return false;
    auto points=load(scope);const auto at=QDateTime::currentMSecsSinceEpoch();
    if(!points.isEmpty()&&points.last().toArray()[0].toInteger()>=at)return false;
    points.append(QJsonArray{at,count,bytes,capacity,used});while(points.size()>maximum_points)points.removeFirst();
    const auto plain=QJsonDocument(QJsonObject{{"schema",2},{"scope",scope},{"points",points}}).toJson(QJsonDocument::Compact);
    const auto encrypted=quick_scan_authority::protect(plain,true);
    const auto generation=grant.value("generation").toString();
    if(encrypted.isEmpty()||!quick_scan_authority::active(generation))return false;
    auto settings=quick_scan_authority::preferences();settings.setValue(history_key+"/"+scope,encrypted);settings.sync();
    if(!quick_scan_authority::active(generation)){settings.remove(history_key+"/"+scope);settings.sync();return false;}
    return settings.status()==QSettings::NoError&&load(scope)==points;
}
class Trend final:public QWidget{
    QJsonArray points_;int series_{2};
public:
    explicit Trend(const QJsonArray& points,QWidget* parent=nullptr):QWidget(parent),points_(valid_points(points)?points:QJsonArray{}){
        setObjectName("storageHistoryChart");setMinimumSize(180,75);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setAccessibleName("Historical scanned media bytes; click to switch to used disk capacity");
        setToolTip("Click to switch Media bytes / Used disk capacity");setCursor(Qt::PointingHandCursor);
        QStringList items;
        for(const auto& v:points_){const auto row=v.toArray();items<<QDateTime::fromMSecsSinceEpoch(row[0].toInteger()).toString(Qt::ISODate)+": "+QString::number(row[2].toInteger())+" bytes";}
        setAccessibleDescription(items.join("; "));
    }
protected:
    void mouseReleaseEvent(QMouseEvent* event)override{
        if(event->button()==Qt::LeftButton){series_=series_==2?4:2;update();event->accept();}
        else QWidget::mouseReleaseEvent(event);
    }
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(QColor("#655b5c"));
        if(points_.size()<2){p.drawText(rect(),Qt::AlignCenter,points_.isEmpty()?"No complete snapshots":"One complete snapshot");return;}
        const auto first=points_.first().toArray(),last=points_.last().toArray();
        const auto begin=first[0].toInteger(),end=last[0].toInteger();
        const auto delta=last[series_].toInteger()-first[series_].toInteger();
        const auto title=(series_==2?QString("Media bytes"):QString("Used capacity"))+"  "+(delta>0?QString("+"):QString())+QString::number(delta)+" B";
        p.drawText(QRectF(8,0,width()-16,16),Qt::AlignLeft|Qt::AlignVCenter,p.fontMetrics().elidedText(title,Qt::ElideRight,qMax(0,width()-16)));
        const QRectF chart=QRectF(rect()).adjusted(8,18,-8,-21);if(chart.width()<=0||chart.height()<=0)return;
        qint64 maximum=0;
        for(const auto& item:points_)maximum=std::max(maximum,item.toArray()[series_].toInteger());
        QPolygonF poly;
        for(const auto& item:points_){
            const auto row=item.toArray();
            const double x=chart.x()+chart.width()*static_cast<double>(row[0].toInteger()-begin)/static_cast<double>(end-begin);
            const double y=chart.bottom()-chart.height()*(maximum?static_cast<double>(row[series_].toInteger())/static_cast<double>(maximum):0.0);
            poly<<QPointF(x,y);
        }
        p.setPen(QPen(QColor("#e5dddd"),1));p.drawLine(chart.bottomLeft(),chart.bottomRight());
        p.setPen(QPen(QColor("#771719"),2));p.drawPolyline(poly);p.setBrush(QColor("#771719"));for(const auto& v:poly)p.drawEllipse(v,2.5,2.5);
        p.setPen(QColor("#655b5c"));p.drawText(QRectF(chart.x(),chart.bottom()+3,chart.width()/2,18),Qt::AlignLeft,QDateTime::fromMSecsSinceEpoch(begin).toString("MM/dd"));
        p.drawText(QRectF(chart.center().x(),chart.bottom()+3,chart.width()/2,18),Qt::AlignRight,QDateTime::fromMSecsSinceEpoch(end).toString("MM/dd"));
    }
};
}
