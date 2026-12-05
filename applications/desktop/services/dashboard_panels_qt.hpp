#pragma once
#include "dashboard_evidence_qt.hpp"
#include <QPainter>
#include <QPaintEvent>
#include <QtMath>
#include <initializer_list>
#include <QHelpEvent>
#include <QToolTip>
#include <algorithm>
#include <vector>

namespace dashboard_panels_qt {
using dashboard_evidence_qt::Count;
using dashboard_evidence_qt::Summary;
enum class Shape {bars,columns,segments};
inline QString number(Count value){return dashboard_evidence_qt::count_text(value);}
inline QString amount(Count value){return dashboard_evidence_qt::bytes_text(value);}
inline QLabel* label(const QString& value,const char* style){
    auto* result=new QLabel(value);result->setObjectName(QString::fromLatin1(style));result->setTextFormat(Qt::PlainText);return result;
}
inline QFrame* card(int id,const QString& title,QVBoxLayout*& column){
    auto* frame=new QFrame;frame->setObjectName("dashboardPanel");frame->setProperty("dashboardPanel",id);
    frame->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    column=new QVBoxLayout(frame);column->setContentsMargins(9,7,9,7);column->setSpacing(4);
    column->addWidget(label(title,"storageSection"));return frame;
}
inline QColor shade(int index){
    static const std::array<QColor,6> colors{QColor("#771719"),QColor("#aa6264"),QColor("#d3a154"),QColor("#ba8f90"),QColor("#847b7c"),QColor("#d7c4c4")};
    return colors[static_cast<std::size_t>(index)%colors.size()];
}
class Chart final:public QWidget{
    struct Row{QString name;Count count;};
    std::vector<Row> rows_;Shape shape_;
    double total_{};bool available_{};
    static constexpr std::size_t visible_categories=6;
public:
    Chart(const QMap<QString,Count>& values,Shape shape,bool available,QWidget* parent=nullptr):QWidget(parent),shape_(shape),available_(available){
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);setMinimumSize(72,38);
        QStringList descriptions;
        for(auto it=values.cbegin();it!=values.cend();++it){rows_.push_back({it.key(),it.value()});total_+=static_cast<double>(it.value());descriptions<<it.key()+": "+number(it.value());}
        std::sort(rows_.begin(),rows_.end(),[](const Row& lhs,const Row& rhs){return lhs.count==rhs.count?lhs.name<rhs.name:lhs.count>rhs.count;});
        setAccessibleDescription(descriptions.join("; "));setToolTip(descriptions.join("\n").left(1600));
        if(rows_.size()>visible_categories){
            Count remainder{};for(std::size_t i=visible_categories-1;i<rows_.size();++i){const auto n=rows_[i].count;remainder=n>std::numeric_limits<Count>::max()-remainder?std::numeric_limits<Count>::max():remainder+n;}
            rows_.resize(visible_categories-1);rows_.push_back({"Other",remainder});
        }
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        auto small_font=font();small_font.setPixelSize(11);painter.setFont(small_font);painter.setPen(QColor("#756b6c"));
        if(rows_.empty()){painter.drawText(rect(),Qt::AlignCenter,available_?"No observations":"Not analyzed");return;}
        const int first=0,last=static_cast<int>(rows_.size());
        const int n=last;double maximum=0;for(const auto& row:rows_)maximum=qMax(maximum,static_cast<double>(row.count));
        const double w=static_cast<double>(width()),h=static_cast<double>(height());
        if(shape_==Shape::columns&&w>=170&&h>=75){
            const double chart_h=h-35,slot=w/static_cast<double>(n);
            painter.setPen(QColor("#e6dede"));painter.drawLine(QPointF(0,chart_h+15),QPointF(w,chart_h+15));
            for(int i=first;i<last;++i){
                const auto& row=rows_[static_cast<std::size_t>(i)];const double x=(i-first)*slot;
                const double bar_h=maximum>0?chart_h*static_cast<double>(row.count)/maximum:0;
                painter.setPen(Qt::NoPen);painter.setBrush(shade(i));painter.drawRoundedRect(QRectF(x+slot*.23,chart_h+15-bar_h,slot*.54,bar_h),2,2);
                painter.setPen(QColor("#30292a"));painter.drawText(QRectF(x,0,slot,14),Qt::AlignCenter,number(row.count));
                painter.drawText(QRectF(x,chart_h+18,slot,16),Qt::AlignCenter,painter.fontMetrics().elidedText(row.name,Qt::ElideRight,qMax(0,qFloor(slot-4))));
            }return;
        }
        double top=0;
        if(shape_==Shape::segments&&total_>0&&h>=62){
            double x=0;painter.setPen(Qt::NoPen);
            for(std::size_t i=0;i<rows_.size();++i){const double part=w*static_cast<double>(rows_[i].count)/total_;painter.setBrush(shade(static_cast<int>(i)));painter.drawRect(QRectF(x,0,part,10));x+=part;}
            top=15;
        }
        const double row_h=(h-top)/static_cast<double>(n);
        const double label_w=w*.48,value_w=qMin(60.,w*.25),bar_w=qMax(1.,w-label_w-value_w-8);
        for(int i=first;i<last;++i){
            const auto& row=rows_[static_cast<std::size_t>(i)];const double y=top+(i-first)*row_h;
            painter.setPen(QColor("#514849"));painter.drawText(QRectF(0,y,label_w-3,row_h),Qt::AlignVCenter|Qt::AlignLeft,
                painter.fontMetrics().elidedText(row.name,Qt::ElideRight,qMax(0,qFloor(label_w-3))));
            const double bar_h=qMin(7.,row_h*.45);
            painter.setPen(Qt::NoPen);painter.setBrush(QColor("#eee8e8"));painter.drawRoundedRect(QRectF(label_w,y+(row_h-bar_h)/2,bar_w,bar_h),3,3);
            painter.setBrush(shade(i));const double fraction=maximum?static_cast<double>(row.count)/maximum:0.;
            painter.drawRoundedRect(QRectF(label_w,y+(row_h-bar_h)/2,bar_w*fraction,bar_h),3,3);
            painter.setPen(QColor("#30292a"));painter.drawText(QRectF(label_w+bar_w+5,y,value_w,row_h),Qt::AlignVCenter|Qt::AlignRight,number(row.count));
        }
    }
};
struct Dimension{QString title,key;Shape shape{Shape::bars};};
// Multiple independent evidence dimensions are rendered in one fixed
// composition chart, not nested cards or pages. Segment widths use the
// observation count within each dimension, never a common file denominator.
class EvidenceMatrix final:public QWidget{
    struct Segment{QString name;Count count;};
    struct Lane{QString title;std::vector<Segment> segments;double total{};};
    std::vector<Lane> lanes_;bool available_{};
public:
    EvidenceMatrix(const Summary& summary,std::initializer_list<Dimension> dimensions,bool available,QWidget* parent=nullptr):QWidget(parent),available_(available){
        setObjectName("dashboardEvidenceMatrix");setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);setMinimumSize(72,48);
        QStringList descriptions;
        for(const auto& dim:dimensions){
            Lane lane;lane.title=dim.title;
            const auto values=summary.distributions.value(dim.key);
            for(auto it=values.cbegin();it!=values.cend();++it){
                lane.segments.push_back({it.key(),it.value()});lane.total+=static_cast<double>(it.value());
                descriptions<<dim.title+" / "+it.key()+": "+number(it.value());
            }
            std::sort(lane.segments.begin(),lane.segments.end(),[](const Segment& lhs,const Segment& rhs){return lhs.count==rhs.count?lhs.name<rhs.name:lhs.count>rhs.count;});
            if(lane.segments.size()>4){
                Count remainder{};for(std::size_t i=3;i<lane.segments.size();++i){const auto n=lane.segments[i].count;remainder=n>std::numeric_limits<Count>::max()-remainder?std::numeric_limits<Count>::max():remainder+n;}
                lane.segments.resize(3);lane.segments.push_back({"Other",remainder});
            }
            lanes_.push_back(std::move(lane));
        }
        setAccessibleDescription(descriptions.join("; "));setToolTip(descriptions.join("\n").left(4000));
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        auto small_font=font();small_font.setPixelSize(11);painter.setFont(small_font);
        const auto has_evidence=std::any_of(lanes_.begin(),lanes_.end(),[](const Lane& lane){return !lane.segments.empty();});
        if(!has_evidence){painter.setPen(QColor("#756b6c"));painter.drawText(rect(),Qt::AlignCenter,available_?"Awaiting observations":"Not analyzed");return;}
        if(lanes_.empty())return;
        const double w=static_cast<double>(width()),h=static_cast<double>(height()),lane_h=h/static_cast<double>(lanes_.size());
        const double name_w=qMin(110.,w*.23),plot_w=qMax(1.,w-name_w-8.);
        for(std::size_t i=0;i<lanes_.size();++i){
            const auto& lane=lanes_[i];const double y=static_cast<double>(i)*lane_h;
            painter.setPen(QColor("#514849"));
            painter.drawText(QRectF(0,y,name_w-4,lane_h),Qt::AlignLeft|Qt::AlignVCenter,painter.fontMetrics().elidedText(lane.title,Qt::ElideRight,qMax(0,qFloor(name_w-4))));
            const double bar_h=qMin(12.,lane_h*.32),bar_y=y+qMax(2.,(lane_h-bar_h-14.)*.5);
            painter.setPen(Qt::NoPen);painter.setBrush(QColor("#eee8e8"));painter.drawRoundedRect(QRectF(name_w,bar_y,plot_w,bar_h),3,3);
            if(lane.total<=0){painter.setPen(QColor("#756b6c"));painter.drawText(QRectF(name_w,y,plot_w,lane_h),Qt::AlignCenter,"No observations");continue;}
            double x=name_w;
            for(std::size_t j=0;j<lane.segments.size();++j){
                const double span=plot_w*static_cast<double>(lane.segments[j].count)/lane.total;
                painter.setBrush(shade(static_cast<int>(j)));painter.drawRect(QRectF(x,bar_y,span,bar_h));x+=span;
            }
            if(lane_h>=26.){
                const double slot=plot_w/static_cast<double>(lane.segments.size());
                for(std::size_t j=0;j<lane.segments.size();++j){
                    const double start=name_w+static_cast<double>(j)*slot;
                    painter.setPen(Qt::NoPen);painter.setBrush(shade(static_cast<int>(j)));painter.drawEllipse(QRectF(start,bar_y+bar_h+5,5,5));
                    painter.setPen(QColor("#514849"));
                    const auto display=lane.segments[j].name+" "+number(lane.segments[j].count);
                    painter.drawText(QRectF(start+8,bar_y+bar_h+1,slot-10,14),Qt::AlignLeft|Qt::AlignVCenter,painter.fontMetrics().elidedText(display,Qt::ElideRight,qMax(0,qFloor(slot-10))));
                }
            }
        }
    }
};
inline QWidget* chart_group(const Summary& summary,const Dimension& dim,bool available){
    auto* chart=new Chart(summary.distributions.value(dim.key),dim.shape,available);
    chart->setObjectName("dashboardChart");chart->setProperty("dimension",dim.key);return chart;
}
inline QWidget* distributions(int id,const QString& title,const Summary& summary,bool available,std::initializer_list<Dimension> dimensions,int columns=1){
    Q_UNUSED(columns);
    QVBoxLayout* col{};auto* panel=card(id,title,col);
    if(dimensions.size()==1)col->addWidget(chart_group(summary,*dimensions.begin(),available),1);
    else col->addWidget(new EvidenceMatrix(summary,dimensions,available),1);
    return panel;
}
inline void stats(QVBoxLayout* col,const QList<QPair<QString,QString>>& values,int columns=2){
    auto* grid=new QGridLayout;grid->setSpacing(5);int index=0;
    for(const auto& item:values){
        auto* block=new QWidget;auto* inner=new QVBoxLayout(block);inner->setContentsMargins(4,2,4,2);inner->setSpacing(1);
        auto* caption=label(item.first,"storageMetricLabel");caption->setMinimumWidth(0);caption->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);caption->setToolTip(item.first);
        inner->addWidget(caption);auto* metric=label(item.second,"storageValue");metric->setMinimumWidth(0);metric->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);metric->setToolTip(item.second);inner->addWidget(metric);
        grid->addWidget(block,index/columns,index%columns);++index;
    }
    for(int c=0;c<columns;++c)grid->setColumnStretch(c,1);
    col->addLayout(grid);
}
inline QWidget* redundancy(const Summary& summary,bool available){
    QVBoxLayout* col{};auto* panel=card(17,"Redundancy & similarity",col);
    const auto value=[&](Count n){return available?number(n):QString("—");};
    stats(col,{{"Exact groups",value(summary.exact_groups)},{"Verified members",value(summary.duplicate_members)},{"Cross-volume groups",value(summary.cross_volume_groups)},
        {"Similarity edges",value(summary.similarity_edges)},{"Similarity clusters",value(summary.similarity_clusters)},{"Hashed files",value(summary.hashed)}},2);
    auto* status=label(available?"Read-only content comparison":"Not analyzed","storageSubtle");col->addWidget(status);col->addStretch();return panel;
}
inline QWidget* recovery(const Summary& summary,bool available){
    QVBoxLayout* col{};auto* panel=card(18,"Reclaimable storage & size outliers",col);
    const auto count=[&](Count n){return available?number(n):QString("—");};
    const auto bytes=[&](Count n){return available?amount(n):QString("—");};
    stats(col,{{"NTFS allocation candidates",bytes(summary.allocation_candidates)},{"Unknown allocation",count(summary.allocation_unknown)},
        {"Size outliers",count(summary.outlier_files)},{"Outlier bytes",bytes(summary.outlier_bytes)}});
    col->addWidget(chart_group(summary,{"Size outlier distribution","Size outliers",Shape::bars},available),1);
    panel->setToolTip("Read-only candidates; allocated bytes are not guaranteed physical recovery.");return panel;
}
}
