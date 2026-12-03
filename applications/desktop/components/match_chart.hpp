#pragma once
#include <QtWidgets>
#include <QPainter>
#include <QLocale>
#include <algorithm>

// The chart paints only counts from a completed review; no illustrative data.
class MatchChart final : public QWidget {
    qint64 exact_{},near_{};
    bool available_{};
    qreal fraction_{1.0};
public:
    explicit MatchChart(QWidget* parent=nullptr):QWidget(parent){
        setMinimumHeight(174);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setAccessibleName("Exact and similar group counts");
    }
    void clear(){available_=false;exact_=0;near_=0;fraction_=1.0;setAccessibleDescription("No completed review");update();}
    void set_counts(qint64 exact_count,qint64 similar_count){
        exact_=exact_count;near_=similar_count;available_=true;fraction_=1.0;
        setAccessibleDescription(QString("Exact groups: %1; similar groups: %2").arg(exact_count).arg(similar_count));update();
    }
    void set_fraction(qreal value){fraction_=std::clamp<qreal>(value,0.0,1.0);update();}
    bool available()const{return available_;}
    qint64 exact()const{return exact_;}
    qint64 similar()const{return near_;}
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal left=12.0,right=static_cast<qreal>(width())-12.0;
        const qreal top=18.0,bottom=static_cast<qreal>(height())-35.0;
        const qreal plot_height=std::max<qreal>(1.0,bottom-top);
        const qreal plot_width=std::max<qreal>(1.0,right-left);
        const qint64 maximum=std::max<qint64>(1,std::max(exact_,near_));
        const QFontMetricsF metrics(font());
        for(int tick=0;tick<=3;++tick){
            const qreal y=bottom-plot_height*static_cast<qreal>(tick)/3.0;
            painter.setPen(QPen(QColor("#e8e3e1"),1.0,Qt::DashLine));
            painter.drawLine(QPointF(left,y),QPointF(right,y));
        }
        const qreal bar_width=std::min<qreal>(84.0,plot_width*0.20);
        const QList<qint64> counts{exact_,near_};
        const QStringList names{"Exact","Similar"};
        const QList<QColor> colors{QColor("#7a1113"),QColor("#c79a96")};
        for(int i=0;i<2;++i){
            const qreal center=left+plot_width*(i==0?0.30:0.70);
            if(available_){
                const qreal bar_height=std::max<qreal>(0.0,(plot_height-22.0)*static_cast<qreal>(counts[i])/static_cast<qreal>(maximum)*fraction_);
                if(bar_height>0.0){
                    painter.setPen(Qt::NoPen);painter.setBrush(colors[i]);
                    painter.drawRoundedRect(QRectF(center-bar_width/2.0,bottom-bar_height,bar_width,bar_height),4.0,4.0);
                }
                painter.setPen(QColor("#342c2d"));
                const auto value=QLocale().toString(counts[i]);
                painter.drawText(QRectF(center-plot_width/4.0,bottom-bar_height-metrics.height()-4.0,plot_width/2.0,metrics.height()),Qt::AlignCenter,value);
            }else{
                painter.setPen(QPen(QColor("#e6dfdd"),1.0,Qt::DashLine));painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(QRectF(center-bar_width/2.0,top+20.0,bar_width,std::max<qreal>(1.0,plot_height-20.0)),4.0,4.0);
            }
            painter.setPen(QColor("#625c5d"));
            painter.drawText(QRectF(center-plot_width/4.0,bottom+8.0,plot_width/2.0,22.0),Qt::AlignCenter,names[i]);
        }
    }
};
