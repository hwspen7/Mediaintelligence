#pragma once
#include <QWidget>
#include <QPainter>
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
        const auto side=std::max(1.0,static_cast<double>(qMin(width(),height()))-24.0);
        const QRectF ring((width()-side)/2.0,(height()-side)/2.0,side,side);
        QPen pen(QColor("#eae5e5"),qMax(12.0,side*0.16),Qt::SolidLine,Qt::FlatCap);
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
        auto center_font=font();center_font.setBold(true);center_font.setPixelSize(side>=155?20:side>=110?16:13);
        painter.setFont(center_font);painter.setPen(QColor("#30292a"));
        painter.drawText(QRectF(0,height()/2.0-(caption_.isEmpty()?14:22),width(),28),Qt::AlignCenter,center_);
        auto caption_font=font();caption_font.setPixelSize(11);painter.setFont(caption_font);painter.setPen(QColor("#655b5c"));
        if(!caption_.isEmpty())painter.drawText(QRectF(0,height()/2.0+3,width(),18),Qt::AlignCenter,caption_);
    }
};
class Activity final:public QWidget{
    QJsonArray history_;
public:
    explicit Activity(const QJsonArray& history,QWidget* owner=nullptr):QWidget(owner),history_(history){
        setObjectName("storageActivityChart");setMinimumHeight(150);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setAccessibleName("Completed Quick Scan history for this session");
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        if(history_.isEmpty()){
            painter.setPen(QColor("#655b5c"));painter.drawText(rect(),Qt::AlignCenter,"No completed scans");return;
        }
        const QRectF plot(50,13,qMax(10,width()-65),qMax(10,height()-44));
        double maximum=1;
        for(const auto& record:history_)maximum=std::max(maximum,static_cast<double>(record.toObject().value("files").toInteger()));
        maximum=std::ceil(maximum/4.0)*4.0;
        auto label_font=font();label_font.setPixelSize(10);painter.setFont(label_font);
        for(int i=0;i<=4;++i){
            const auto y=plot.bottom()-plot.height()*static_cast<double>(i)/4.0;
            painter.setPen(QPen(QColor("#eae5e5"),1,Qt::DashLine));painter.drawLine(QPointF(plot.left(),y),QPointF(plot.right(),y));
            painter.setPen(QColor("#655b5c"));
            const auto tick=qRound64(maximum*i/4.0);
            const auto label=tick>=1000?QString::number(static_cast<double>(tick)/1000.0,'f',1)+"k":QString::number(tick);
            painter.drawText(QRectF(0,y-9,43,18),Qt::AlignRight|Qt::AlignVCenter,label);
        }
        QPolygonF points;
        for(qsizetype i=0;i<history_.size();++i){
            const auto sample=history_[i].toObject();
            const auto x=history_.size()==1?plot.center().x():plot.left()+plot.width()*static_cast<double>(i)/static_cast<double>(history_.size()-1);
            const auto y=plot.bottom()-plot.height()*static_cast<double>(sample.value("files").toInteger())/maximum;
            points<<QPointF(x,y);
            if(i==0||i==history_.size()-1||history_.size()<=4){
                painter.setPen(QColor("#655b5c"));
                painter.drawText(QRectF(x-35,plot.bottom()+7,70,18),Qt::AlignCenter,sample.value("time").toString().right(5));
            }
        }
        if(points.size()>1){
            auto area=points;area<<QPointF(points.last().x(),plot.bottom())<<QPointF(points.first().x(),plot.bottom());
            painter.setPen(Qt::NoPen);painter.setBrush(QColor("#f4e6e6"));painter.drawPolygon(area);
            painter.setPen(QPen(QColor("#771719"),2));painter.setBrush(Qt::NoBrush);painter.drawPolyline(points);
        }
        painter.setPen(QPen(QColor("#771719"),2));painter.setBrush(Qt::white);
        for(const auto& point:points)painter.drawEllipse(point,3.5,3.5);
    }
};
}
