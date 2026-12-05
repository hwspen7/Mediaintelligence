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
    std::vector<Row> rows_;int page_{};Shape shape_;
    double total_{};bool available_{};
    static constexpr int per_page=4;
public:
    Chart(const QMap<QString,Count>& values,Shape shape,bool available,QWidget* parent=nullptr):QWidget(parent),shape_(shape),available_(available){
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);setMinimumSize(72,38);
        QStringList descriptions;
        for(auto it=values.cbegin();it!=values.cend();++it){rows_.push_back({it.key(),it.value()});total_+=static_cast<double>(it.value());descriptions<<it.key()+": "+number(it.value());}
        std::sort(rows_.begin(),rows_.end(),[](const Row& lhs,const Row& rhs){return lhs.count==rhs.count?lhs.name<rhs.name:lhs.count>rhs.count;});
        setAccessibleDescription(descriptions.join("; "));setToolTip(descriptions.join("\n").left(1600));
    }
    int pages()const{return qMax(1,(static_cast<int>(rows_.size())+per_page-1)/per_page);}
    void set_page(int page){page_=qBound(0,page,pages()-1);update();}
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        auto small_font=font();small_font.setPixelSize(11);painter.setFont(small_font);painter.setPen(QColor("#756b6c"));
        if(rows_.empty()){painter.drawText(rect(),Qt::AlignCenter,available_?"No observations":"Not analyzed");return;}
        const int first=page_*per_page,last=qMin(static_cast<int>(rows_.size()),first+per_page);
        const int n=last-first;const double maximum=static_cast<double>(rows_.front().count);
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
inline QWidget* chart_group(const Summary& summary,const Dimension& dim,bool available){
    auto* group=new QWidget;auto* col=new QVBoxLayout(group);col->setContentsMargins(0,0,0,0);col->setSpacing(2);
    auto* header=new QHBoxLayout;header->setSpacing(3);auto* title=label(dim.title,"storageSubtle");title->setMinimumWidth(0);title->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);title->setToolTip(dim.title);header->addWidget(title,1);
    auto* chart=new Chart(summary.distributions.value(dim.key),dim.shape,available);
    chart->setObjectName("dashboardChart");chart->setProperty("dimension",dim.key);
    if(chart->pages()>1){
        auto* prev=new QToolButton;prev->setText("‹");prev->setFixedSize(18,18);prev->setAccessibleName("Previous "+dim.title);
        auto* next=new QToolButton;next->setText("›");next->setFixedSize(18,18);next->setAccessibleName("Next "+dim.title);
        auto* index=label(QString("1/%1").arg(chart->pages()),"storageSubtle");
        auto current=std::make_shared<int>(0);
        const auto sync=[=]{chart->set_page(*current);index->setText(QString("%1/%2").arg(*current+1).arg(chart->pages()));prev->setEnabled(*current>0);next->setEnabled(*current+1<chart->pages());};
        QObject::connect(prev,&QToolButton::clicked,group,[=]{if(*current>0)--*current;sync();});
        QObject::connect(next,&QToolButton::clicked,group,[=]{if(*current+1<chart->pages())++*current;sync();});
        header->addWidget(prev);header->addWidget(index);header->addWidget(next);sync();
    }
    col->addLayout(header);col->addWidget(chart,1);return group;
}
inline QWidget* distributions(int id,const QString& title,const Summary& summary,bool available,std::initializer_list<Dimension> dimensions,int columns=1){
    QVBoxLayout* col{};auto* panel=card(id,title,col);auto* grid=new QGridLayout;grid->setContentsMargins(0,0,0,0);grid->setSpacing(6);
    int index=0;for(const auto& dim:dimensions){grid->addWidget(chart_group(summary,dim,available),index/columns,index%columns);++index;}
    for(int c=0;c<columns;++c)grid->setColumnStretch(c,1);
    for(int r=0;r<(index+columns-1)/columns;++r)grid->setRowStretch(r,1);
    col->addLayout(grid,1);return panel;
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
