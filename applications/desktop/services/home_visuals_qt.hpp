#pragma once
#include "home_inventory_qt.hpp"
#include "dashboard_charts_qt.hpp"
#include <QDate>
#include <QJsonDocument>
#include <QPainterPath>
namespace home_visuals_qt {
using home_inventory_qt::Inventory;
using U=home_inventory_qt::U;
inline const QColor wine("#771719"),blue("#527b91"),gold("#b58b49"),teal("#4d8883"),muted("#655b5c"),track("#ece9e9");
enum class Kind{Calendar,Depth,Density,Allocation,Attributes,Exceptions};
class Plot final:public QWidget{
    struct Hit{QRectF box;QString tip;};
    struct Volume{QString name;Inventory inventory;};
    std::vector<Hit> hits_;std::vector<Volume> volumes_;Inventory inventory_;Kind kind_;bool valid_{},complete_{};
    void hit(const QRectF& box,const QString& tip){if(!box.isEmpty())hits_.push_back({box,tip});}
    static void label(QPainter& p,const QRectF& r,const QString& value,Qt::Alignment align=Qt::AlignCenter){p.setPen(muted);p.drawText(r,align,value);}
    void calendar(QPainter& p){
        const auto reference=QDate(1601,1,1).addDays(static_cast<qint64>(inventory_.reference_day));
        const auto first=reference.addDays(-364),start=first.addDays(1-first.dayOfWeek());
        const int weeks=static_cast<int>(start.daysTo(reference)/7+1);
        const qreal cell=qMin((width()-4.)/weeks,(height()-15.)/7.);
        if(cell<2)return;
        const qreal left=(width()-weeks*cell)/2.;
        const auto maximum=*std::max_element(inventory_.calendar.begin(),inventory_.calendar.end());
        const std::array<QColor,5> colors{QColor("#eee9e9"),QColor("#d8b9bd"),QColor("#b57e85"),QColor("#9a4a54"),wine};
        for(int w=0;w<weeks;++w){const auto date=start.addDays(w*7);
            if(w==0||date.month()!=date.addDays(-7).month())label(p,QRectF(left+w*cell,0,cell*4,13),date.toString("MMM"),Qt::AlignLeft|Qt::AlignVCenter);}
        for(std::size_t age=0;age<inventory_.calendar.size();++age){
            const auto date=reference.addDays(-static_cast<qint64>(age));const auto offset=start.daysTo(date);const auto count=inventory_.calendar[age];
            const int strength=count&&maximum?qBound(1,qCeil(4.*std::log1p(static_cast<double>(count))/std::log1p(static_cast<double>(maximum))),4):0;
            const QRectF box(left+static_cast<qreal>(offset/7)*cell,14+static_cast<qreal>(offset%7)*cell,cell,cell);
            p.setPen(Qt::NoPen);p.setBrush(colors[static_cast<std::size_t>(strength)]);p.drawRoundedRect(box.adjusted(.7,.7,-.7,-.7),1.2,1.2);
            hit(box,date.toString("ddd, MMM d, yyyy")+" (UTC)\n"+dashboard_charts_qt::files_label(count)+" observed media files modified"+(complete_?QString():QString("\nPartial inventory")));
        }
    }
    template<std::size_t N> void bins(QPainter& p,const std::array<U,N>& values,const std::array<const char*,N>& names,bool area){
        const QRectF plot=QRectF(rect()).adjusted(2,13,-2,-15);if(plot.height()<=0||plot.width()<=0)return;
        const auto maximum=*std::max_element(values.begin(),values.end());const qreal step=plot.width()/static_cast<qreal>(N);
        QPainterPath path;path.moveTo(plot.bottomLeft());p.setPen(QPen(track,1));p.drawLine(plot.bottomLeft(),plot.bottomRight());
        for(std::size_t i=0;i<N;++i){const qreal x=plot.left()+static_cast<qreal>(i)*step,h=maximum?plot.height()*static_cast<qreal>(values[i])/static_cast<qreal>(maximum):0.;
            if(area){path.lineTo(x,plot.bottom()-h);path.lineTo(x+step,plot.bottom()-h);}
            else{p.setPen(Qt::NoPen);p.setBrush(gold);p.drawRoundedRect(QRectF(x+step*.2,plot.bottom()-h,step*.6,h),2,2);}
            label(p,QRectF(x,0,step,13),dashboard_charts_qt::compact_count(values[i]));label(p,QRectF(x,plot.bottom()+1,step,14),QString::fromLatin1(names[i]));
            hit(QRectF(x,0,step,height()),QString::fromLatin1(names[i])+"\n"+dashboard_charts_qt::files_label(values[i])+(area?" media files":" folders"));
        }
        if(area){path.lineTo(plot.bottomRight());path.closeSubpath();QColor fill=blue;fill.setAlpha(55);p.fillPath(path,fill);p.setPen(QPen(blue,1.4));p.drawPath(path);}
    }
    void allocation(QPainter& p){
        std::vector<Volume> known;U maximum=0;
        for(const auto& v:volumes_)if(v.inventory.allocation_files){known.push_back(v);maximum=std::max({maximum,v.inventory.logical,v.inventory.allocated});}
        if(known.empty()){label(p,rect(),"Allocation unavailable");return;}
        label(p,QRectF(0,0,width()/2.,13),"Logical (blue)",Qt::AlignLeft);label(p,QRectF(width()/2.,0,width()/2.,13),"Allocated (wine)",Qt::AlignRight);
        const auto count=std::min<std::size_t>(5,known.size());const qreal row=(height()-14.)/static_cast<qreal>(count),span=qMax<qreal>(1,width()-36.);
        for(std::size_t i=0;i<count;++i){const auto& v=known[i];const qreal y=14+(static_cast<qreal>(i)+.5)*row;
            const auto x=[&](U n){return 28.+(maximum?span*static_cast<qreal>(n)/static_cast<qreal>(maximum):0.);};
            const auto a=x(v.inventory.logical),b=x(v.inventory.allocated);
            label(p,QRectF(0,y-row/2,26,row),v.name,Qt::AlignLeft|Qt::AlignVCenter);p.setPen(QPen(track,2));p.drawLine(QPointF(28,y),QPointF(28+span,y));
            p.setPen(QPen(QColor("#b9aeb0"),2));p.drawLine(QPointF(a,y),QPointF(b,y));p.setPen(Qt::NoPen);p.setBrush(blue);p.drawEllipse(QPointF(a,y),3.5,3.5);p.setBrush(wine);p.drawEllipse(QPointF(b,y),2.5,2.5);
            hit(QRectF(0,y-row/2,width(),row),v.name+"\nLogical: "+dashboard_charts_qt::bytes_label(v.inventory.logical)+"\nAllocated: "+dashboard_charts_qt::bytes_label(v.inventory.allocated)+"\n"+dashboard_charts_qt::files_label(v.inventory.allocation_files)+" matched entries; not unique physical extents.");
        }
    }
    void attributes(QPainter& p){
        if(!inventory_.attribute_files){label(p,rect(),"Attributes unavailable");return;}
        const std::array<const char*,4> names{"Read-only","Compressed","Sparse","Encrypted"};
        const qreal left=73,top=14,w=(width()-left)/qMax<qreal>(1,static_cast<qreal>(volumes_.size())),h=(height()-top)/4.;
        for(std::size_t i=0;i<4;++i){
            label(p,QRectF(0,top+static_cast<qreal>(i)*h,left-3,h),QString::fromLatin1(names[i]),Qt::AlignLeft|Qt::AlignVCenter);
            for(std::size_t j=0;j<volumes_.size();++j){const auto& v=volumes_[j];const auto n=v.inventory.attributes[i],denominator=v.inventory.attribute_files;
                const qreal x=left+static_cast<qreal>(j)*w,y=top+static_cast<qreal>(i)*h;
                if(i==0)label(p,QRectF(x,0,w,top),v.name);
                const auto cell=QRectF(x,y,w,h).adjusted(1,1,-1,-1);
                const double fraction=denominator?static_cast<double>(n)/static_cast<double>(denominator):0.;
                QColor color=teal;color.setAlpha(n?qBound(40,qRound(55+200*std::sqrt(fraction)),255):12);p.setPen(Qt::NoPen);p.setBrush(color);p.drawRoundedRect(cell,2,2);
                if(w>20&&h>10){p.setPen(fraction>.5?QColor(Qt::white):muted);p.drawText(cell,Qt::AlignCenter,denominator?dashboard_charts_qt::compact_count(n):QString("—"));}
                hit(cell,v.name+" · "+QString::fromLatin1(names[i])+"\n"+dashboard_charts_qt::files_label(n)+" / "+dashboard_charts_qt::files_label(denominator)+" observed entries");
            }
        }
    }
    void exceptions(QPainter& p){
        const std::array<const char*,3> names{"Zero-byte","Missing time","Future time"};
        const auto maximum=*std::max_element(inventory_.exceptions.begin(),inventory_.exceptions.end());
        const qreal row=height()/3.,left=82,span=qMax<qreal>(1,width()-left-46.);
        for(std::size_t i=0;i<3;++i){const auto count=inventory_.exceptions[i];const qreal y=(static_cast<qreal>(i)+.5)*row;
            label(p,QRectF(0,y-row/2,left-4,row),QString::fromLatin1(names[i]),Qt::AlignLeft|Qt::AlignVCenter);
            p.setPen(QPen(track,2));p.drawLine(QPointF(left,y),QPointF(left+span,y));const qreal x=left+(maximum?span*static_cast<qreal>(count)/static_cast<qreal>(maximum):0.);
            p.setPen(QPen(wine,2));p.drawLine(QPointF(left,y),QPointF(x,y));p.setPen(Qt::NoPen);p.setBrush(wine);p.drawEllipse(QPointF(x,y),3.5,3.5);
            label(p,QRectF(left+span+6,y-row/2,40,row),dashboard_charts_qt::compact_count(count),Qt::AlignRight|Qt::AlignVCenter);
            hit(QRectF(0,y-row/2,width(),row),QString::fromLatin1(names[i])+"\n"+dashboard_charts_qt::files_label(count)+" observed entries");
        }
    }
public:
    explicit Plot(Kind kind,const QJsonObject& report,QWidget* parent=nullptr):QWidget(parent),kind_(kind){
        valid_=home_inventory_qt::aggregate(report,inventory_);complete_=report.value("complete").toBool();
        setMinimumSize(80,48);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        if(valid_&&(kind==Kind::Allocation||kind==Kind::Attributes)){const auto records=report.value("volumes").toObject();for(auto it=records.begin();it!=records.end();++it){Inventory v;if(home_inventory_qt::aggregate(it.value().toObject(),v))volumes_.push_back({it.key().left(2),v});}}
        switch(kind){
        case Kind::Calendar:setObjectName("storageAgeHeatmap");setAccessibleName("Media modification calendar, UTC");break;
        case Kind::Depth:setObjectName("storageDirectoryDepth");break;
        case Kind::Density:setObjectName("storageFolderDensity");break;
        case Kind::Allocation:setObjectName("storageAllocation");break;
        case Kind::Attributes:setObjectName("storageFileAttributes");break;
        case Kind::Exceptions:setObjectName("storageMetadataExceptions");break;
        }
        setAccessibleDescription(valid_?QString::fromUtf8(QJsonDocument(home_inventory_qt::json(inventory_)).toJson(QJsonDocument::Compact)):QString("Not indexed"));
    }
protected:
    void paintEvent(QPaintEvent*)override{
        hits_.clear();QPainter p(this);p.setRenderHint(QPainter::Antialiasing);auto f=font();f.setPixelSize(10);p.setFont(f);
        if(!valid_){label(p,rect(),"Not indexed");return;}
        switch(kind_){
        case Kind::Calendar:calendar(p);break;
        case Kind::Depth:bins(p,inventory_.depth,std::array<const char*,7>{"0","1","2","3","4","5","6+"},true);break;
        case Kind::Density:bins(p,inventory_.density,std::array<const char*,7>{"1","2-10","11-50","51-100","101-500","501-1k",">1k"},false);break;
        case Kind::Allocation:allocation(p);break;
        case Kind::Attributes:attributes(p);break;
        case Kind::Exceptions:exceptions(p);break;
        }
    }
    bool event(QEvent* e)override{
        if(e->type()==QEvent::ToolTip){const auto* h=static_cast<QHelpEvent*>(e);for(const auto& value:hits_)if(value.box.contains(h->pos())){QToolTip::showText(h->globalPos(),value.tip,this);return true;}QToolTip::hideText();return true;}
        return QWidget::event(e);
    }
};
}
