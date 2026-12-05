#pragma once
#include <QWidget>
#include <QPainter>
#include <QFontMetrics>
#include <QtMath>
#include <QPaintEvent>
#include <QPolygonF>
#include <QJsonArray>
#include <QJsonObject>
#include <QDateTime>
#include <QLocale>
#include <array>
#include <algorithm>
#include <cmath>

namespace storage_charts {
inline const std::array<QColor,3> media_category_colors{QColor("#771719"),QColor("#bc7779"),QColor("#d5a34e")};
class Distribution final:public QWidget{
    std::array<double,3> values_{};
    QString center_,caption_;
    bool scanned_{};
public:
    Distribution(const std::array<double,3>& values,const QString& center,const QString& caption,bool scanned,QWidget* owner=nullptr):
        QWidget(owner),values_(values),center_(center),caption_(caption),scanned_(scanned){
        setObjectName("storageDistributionChart");setMinimumSize(112,104);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setAccessibleName(scanned?center+" "+caption:"Media not scanned");
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        const auto extent=static_cast<double>(qMin(width(),height()));
        const auto side=qMax(1.,extent*.81);
        const auto stroke=qMax(5.,side*.14);
        const QRectF ring((width()-side)/2.0,(height()-side)/2.0,side,side);
        QPen pen(QColor("#eae5e5"),stroke,Qt::SolidLine,Qt::FlatCap);
        painter.setPen(pen);painter.drawEllipse(ring);
        const auto total=values_[0]+values_[1]+values_[2];
        if(scanned_&&total>0){
            int consumed=0;
            for(std::size_t i=0;i<values_.size();++i){
                const auto angle=i+1==values_.size()?5760-consumed:qBound(0,qRound(5760.0*values_[i]/total),5760-consumed);
                if(angle>0){pen.setColor(storage_charts::media_category_colors[i]);painter.setPen(pen);painter.drawArc(ring,1440-consumed,-angle);}
                consumed+=angle;
            }
        }
        // Keep the numeric amount and its unit inside the ring even at
        // compact heights. Scope is already visible in the Home status strip.
        const auto inner=qMax(1.,side-stroke-5.);
        auto center_font=font();center_font.setBold(true);
        int pixels=qBound(8,qRound(inner*.22),17);
        center_font.setPixelSize(pixels);
        const auto separator=center_.lastIndexOf(' ');
        const bool split=separator>0&&inner>=26&&QFontMetrics(center_font).horizontalAdvance(center_)>inner*.91;
        const auto primary=split?center_.left(separator):center_;
        const auto secondary=split?center_.mid(separator+1):(inner>=52?caption_:QString());
        while(pixels>8&&QFontMetrics(center_font).horizontalAdvance(primary)>inner*.91)center_font.setPixelSize(--pixels);
        painter.setFont(center_font);painter.setPen(QColor("#30292a"));
        const double line_height=static_cast<double>(QFontMetrics(center_font).height());
        const auto text_rect=QRectF((width()-inner)/2.,height()/2.-line_height/2.-(secondary.isEmpty()?0.:5.),inner,line_height);
        painter.drawText(text_rect,Qt::AlignCenter,QFontMetrics(center_font).elidedText(primary,Qt::ElideRight,qMax(0,qFloor(inner*.91))));
        if(!secondary.isEmpty()){
            auto caption_font=font();caption_font.setPixelSize(9);painter.setFont(caption_font);painter.setPen(QColor("#655b5c"));
            painter.drawText(QRectF((width()-inner)/2.,text_rect.bottom()-1,inner,11),Qt::AlignCenter,
                QFontMetrics(caption_font).elidedText(secondary,Qt::ElideRight,qMax(0,qFloor(inner))));
        }
    }
};
class CapacityRing final:public QWidget{
    qint64 capacity_{},free_{};
    QString label_;
public:
    CapacityRing(qint64 capacity,qint64 free,const QString& label,QWidget* owner=nullptr):
        QWidget(owner),capacity_(capacity),free_(free),label_(label){
        setObjectName("storageCapacityChart");setMinimumSize(112,104);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setAccessibleName(capacity_>0?label+" used":"Capacity unavailable");
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        const auto side=qMax(1.0,static_cast<double>(qMin(width(),height()))-24.0);
        const QRectF ring((width()-side)/2.0,(height()-side)/2.0,side,side);
        QPen pen(QColor("#eae5e5"),qMax(12.0,side*0.16),Qt::SolidLine,Qt::FlatCap);
        painter.setPen(pen);painter.drawEllipse(ring);
        if(capacity_>0){
            pen.setColor(QColor("#771719"));painter.setPen(pen);
            const auto angle=qBound(0,qRound(5760.0*static_cast<double>(capacity_-free_)/static_cast<double>(capacity_)),5760);
            if(angle>0)painter.drawArc(ring,1440,-angle);
        }
        auto number_font=font();number_font.setBold(true);number_font.setPixelSize(side>=155?20:side>=110?16:13);
        painter.setFont(number_font);painter.setPen(QColor("#30292a"));
        painter.drawText(QRectF(0,height()/2.0-22,width(),28),Qt::AlignCenter,label_);
        auto detail_font=font();detail_font.setPixelSize(11);painter.setFont(detail_font);painter.setPen(QColor("#655b5c"));
        if(capacity_>0)painter.drawText(QRectF(0,height()/2.0+3,width(),18),Qt::AlignCenter,
            QString::number(100.0*static_cast<double>(capacity_-free_)/static_cast<double>(capacity_),'f',1)+"% used");
    }
};
}
