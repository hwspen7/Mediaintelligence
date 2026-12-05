#pragma once
#include "storage_profile_qt.hpp"
#include "../components/storage_charts.hpp"
#include <QPainterPath>
#include <QWidget>
#include <QPainter>
#include <QHelpEvent>
#include <QToolTip>
#include <QLocale>
#include <QStringList>
#include <QtMath>
#include <array>
#include <algorithm>
#include <cmath>
#include <vector>

namespace dashboard_charts_qt {
inline QString bytes_label(quint64 n){
    constexpr std::array<const char*,6> units{"B","KiB","MiB","GiB","TiB","PiB"};
    auto value=static_cast<long double>(n);std::size_t i=0;
    while(value>=1024&&i+1<units.size()){value/=1024;++i;}
    return QString::number(static_cast<double>(value),'f',i?1:0)+" "+QString::fromLatin1(units[i]);
}
inline QString files_label(quint64 n){return QLocale(QLocale::English,QLocale::UnitedStates).toString(n);}
inline QString compact_count(quint64 n){
    if(n<1000)return QString::number(n);
    if(n<1000000)return QString::number(static_cast<double>(n)/1000.,'f',n<10000?1:0)+"k";
    return QString::number(static_cast<double>(n)/1000000.,'f',1)+"m";
}
inline QColor tint(double strength){
    const QColor base("#771719"),paper("#f2ecec");
    const auto c=[strength](int a,int b){return qRound(a+(b-a)*strength);};
    return QColor(c(paper.red(),base.red()),c(paper.green(),base.green()),c(paper.blue(),base.blue()));
}
struct WeightedIndex {std::size_t index{};long double weight{};};
struct Tile{std::size_t index{};QRectF rect;};
inline void partition(const std::vector<WeightedIndex>& values,std::size_t first,std::size_t last,QRectF area,std::vector<Tile>& cells){
    if(first>=last)return;
    if(last-first==1){cells.push_back({values[first].index,area});return;}
    long double total=0;for(auto i=first;i<last;++i)total+=values[i].weight;
    auto split=first+1;auto left=values[first].weight;
    while(split+1<last&&std::abs(total/2-left-values[split].weight)<std::abs(total/2-left)){left+=values[split].weight;++split;}
    const auto fraction=static_cast<double>(left/total);
    if(area.width()>=area.height()){
        const auto w=area.width()*fraction;
        partition(values,first,split,QRectF(area.x(),area.y(),w,area.height()),cells);
        partition(values,split,last,QRectF(area.x()+w,area.y(),area.width()-w,area.height()),cells);
    }else{
        const auto h=area.height()*fraction;
        partition(values,first,split,QRectF(area.x(),area.y(),area.width(),h),cells);
        partition(values,split,last,QRectF(area.x(),area.y()+h,area.width(),area.height()-h),cells);
    }
}
class MediaStrip final:public QWidget{
    std::array<double,3> values_{};double maximum_{};bool known_{};
public:
    MediaStrip(const std::array<double,3>& values,double maximum,bool known,QWidget* parent=nullptr):QWidget(parent),values_(values),maximum_(maximum),known_(known){
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        QStringList details;const QStringList names{"Images","Videos","Audio"};
        for(int i=0;i<3;++i)details<<names[i]+": "+(known_?bytes_label(static_cast<quint64>(values_[static_cast<std::size_t>(i)])):QString("Not indexed"));
        setToolTip(details.join("\n"));setAccessibleDescription(details.join("; "));
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        const QRectF track=QRectF(rect()).adjusted(0,1,0,-1);if(track.width()<=0||track.height()<=0)return;
        QPainterPath clip;clip.addRoundedRect(track,4,4);painter.fillPath(clip,QColor("#ece9e9"));painter.setClipPath(clip);
        if(!known_||maximum_<=0)return;
        qreal x=track.left();
        for(std::size_t i=0;i<values_.size();++i){const qreal w=qMin(track.right()-x,track.width()*values_[i]/maximum_);if(w<=0)continue;
            painter.fillRect(QRectF(x,track.top(),w,track.height()),storage_charts::media_category_colors[i]);x+=w;}
    }
};
class FormatTreemap final:public QWidget{
    struct Entry{QString name;quint64 bytes{},files{};};
    std::vector<Entry> entries_;std::vector<Tile> tiles_;
    bool valid_{},has_bytes_{};
public:
    explicit FormatTreemap(const QJsonObject& observed,QWidget* parent=nullptr):QWidget(parent){
        setObjectName("storageFormatTreemap");setMinimumSize(120,76);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        storage_profile_qt::Profile format_profile;valid_=storage_profile_qt::parse(observed,format_profile);
        if(valid_)for(std::size_t i=0;i<format_profile.formats.size();++i){
            const auto& v=format_profile.formats[i];
            if(v.files){entries_.push_back({storage_profile_qt::extension(i).toUpper(),v.bytes,v.files});has_bytes_=has_bytes_||v.bytes!=0;}
        }
        setAccessibleName("File extension treemap");
        QStringList descriptions;
        for(const auto& e:entries_)descriptions<<e.name+": "+files_label(e.files)+" files, "+bytes_label(e.bytes);
        setAccessibleDescription(!valid_?QString("Not indexed"):descriptions.join("; "));
        setToolTip("Area represents logical media bytes; if all files have zero size, area represents file count.");
    }
    double tile_area(const QString& extension)const{
        for(const auto& tile:tiles_)if(entries_[tile.index].name==extension)return tile.rect.width()*tile.rect.height();
        return 0;
    }
    double painted_area()const{double result=0;for(const auto& tile:tiles_)result+=tile.rect.width()*tile.rect.height();return result;}
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);tiles_.clear();
        const QRectF area=QRectF(rect()).adjusted(2,2,-2,-2);
        if(area.width()<=0||area.height()<=0)return;
        if(!valid_||entries_.empty()){p.setPen(QColor("#655b5c"));p.drawText(area,Qt::AlignCenter,valid_?"No media":"Not indexed");return;}
        std::vector<WeightedIndex> weights;
        for(std::size_t i=0;i<entries_.size();++i){
            const auto& e=entries_[i];const auto weight=has_bytes_?e.bytes:e.files;
            if(weight)weights.push_back({i,static_cast<long double>(weight)});
        }
        std::sort(weights.begin(),weights.end(),[](const WeightedIndex& a,const WeightedIndex& b){return a.weight==b.weight?a.index<b.index:a.weight>b.weight;});
        partition(weights,0,weights.size(),area,tiles_);
        for(std::size_t i=0;i<tiles_.size();++i){
            const auto& cell=tiles_[i];const auto& e=entries_.at(cell.index);const auto tile=cell.rect;
            const double shade=0.9-0.48*static_cast<double>(i%7)/6.0;
            p.fillRect(tile,tint(shade));p.setPen(QPen(Qt::white,1));p.drawRect(tile.adjusted(0,0,-1,-1));
            const auto title=tile.adjusted(4,3,-4,-3);
            if(title.width()>0&&title.height()>0){
                p.save();p.setClipRect(title);p.setPen(shade>.62?QColor(Qt::white):QColor("#30292a"));
                auto f=font();f.setPixelSize(11);f.setBold(true);p.setFont(f);
                const auto metrics=p.fontMetrics();
                const bool titleFits=metrics.horizontalAdvance(e.name)<=title.width()&&metrics.height()<=title.height();
                if(titleFits)p.drawText(title,Qt::AlignLeft|Qt::AlignTop,e.name);
                f.setBold(false);f.setPixelSize(10);p.setFont(f);
                const auto amount=has_bytes_?bytes_label(e.bytes):files_label(e.files);
                if(titleFits&&p.fontMetrics().horizontalAdvance(amount)<=title.width()&&metrics.height()+p.fontMetrics().height()+2<=title.height())
                    p.drawText(title,Qt::AlignLeft|Qt::AlignBottom,amount);
                p.restore();
            }
        }
    }
    bool event(QEvent* e)override{
        if(e->type()==QEvent::ToolTip){
            auto* h=static_cast<QHelpEvent*>(e);
            for(const auto& tile:tiles_)if(tile.rect.contains(h->pos())){
                const auto& row=entries_.at(tile.index);QToolTip::showText(h->globalPos(),row.name+" · "+files_label(row.files)+" files · "+bytes_label(row.bytes),this);return true;
            }
            QToolTip::hideText();return true;
        }
        return QWidget::event(e);
    }
};
class FormatRanking final:public QWidget{
    struct Entry{QString name;quint64 bytes{},files{};};
    std::vector<Entry> entries_;
    bool valid_{},has_bytes_{},dots_{};
public:
    explicit FormatRanking(const QJsonObject& observed,QWidget* parent=nullptr,bool dots=false):QWidget(parent),dots_(dots){
        setObjectName("storageFormatRanking");setMinimumSize(160,78);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        storage_profile_qt::Profile profile;valid_=storage_profile_qt::parse(observed,profile);
        if(valid_)for(std::size_t i=0;i<profile.formats.size();++i){
            const auto& row=profile.formats[i];
            if(row.files){entries_.push_back({storage_profile_qt::extension(i).toUpper(),row.bytes,row.files});has_bytes_|=row.bytes>0;}
        }
        std::sort(entries_.begin(),entries_.end(),[this](const Entry& a,const Entry& b){
            const auto lhs=has_bytes_?a.bytes:a.files,rhs=has_bytes_?b.bytes:b.files;
            return lhs==rhs?a.name<b.name:lhs>rhs;
        });
        QStringList descriptions;
        for(const auto& row:entries_)descriptions<<row.name+": "+files_label(row.files)+" files, "+bytes_label(row.bytes);
        setAccessibleName("File formats ranked by media size");
        setAccessibleDescription(valid_?descriptions.join("; "):QString("Not indexed"));
        setToolTip("Ranked by logical media bytes; zero-byte results use file count.");
    }
    quint64 bytes_for(const QString& extension)const{
        for(const auto& row:entries_)if(row.name==extension)return row.bytes;
        return 0;
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        if(!valid_||entries_.empty()){
            p.setPen(QColor("#655b5c"));p.drawText(rect(),Qt::AlignCenter,valid_?"No media":"Not indexed");return;
        }
        auto title=font();title.setPixelSize(11);p.setFont(title);
        const auto count=std::min<std::size_t>(5,entries_.size());
        const qreal row_height=static_cast<qreal>(height())/static_cast<qreal>(count);
        const qreal label_width=57,value_width=83,bar_width=qMax<qreal>(18,width()-label_width-value_width-16);
        const auto max_weight=has_bytes_?entries_.front().bytes:entries_.front().files;
        const QColor colors[]{QColor("#771719"),QColor("#9b424b"),QColor("#b26d76"),QColor("#c3949a"),QColor("#d0abae")};
        for(std::size_t i=0;i<count;++i){
            const auto& row=entries_[i];const qreal top=static_cast<qreal>(i)*row_height;
            const auto weight=has_bytes_?row.bytes:row.files;
            p.setPen(QColor("#30292a"));
            p.drawText(QRectF(2,top,label_width-4,row_height),Qt::AlignLeft|Qt::AlignVCenter,
                p.fontMetrics().elidedText(row.name,Qt::ElideRight,static_cast<int>(label_width-5)));
            const QRectF track(label_width,top+row_height/2-4,bar_width,8);
            p.setPen(dots_?QPen(QColor("#d5babb"),2):Qt::NoPen);p.setBrush(dots_?Qt::NoBrush:QBrush(QColor("#eee8e8")));
            if(dots_)p.drawLine(QPointF(track.left(),track.center().y()),QPointF(track.right(),track.center().y()));else p.drawRoundedRect(track,4,4);
            if(max_weight&&weight){const auto length=qMax<qreal>(5,bar_width*static_cast<qreal>(weight)/static_cast<qreal>(max_weight));
                p.setPen(Qt::NoPen);p.setBrush(colors[i]);
                if(dots_)p.drawEllipse(QPointF(track.x()+length,track.center().y()),4,4);
                else p.drawRoundedRect(QRectF(track.x(),track.y(),length,track.height()),4,4);}
            p.setPen(QColor("#30292a"));
            p.drawText(QRectF(label_width+bar_width+5,top,value_width-5,row_height),Qt::AlignRight|Qt::AlignVCenter,
                has_bytes_?bytes_label(row.bytes):files_label(row.files));
        }
    }
};
class MediaAgeHeatmap final:public QWidget{
    storage_profile_qt::Profile profile_;
    bool valid_{},bars_{};std::array<std::array<QRectF,storage_profile::age_count>,3> cells_{};
    inline static const std::array<const char*,7> age_labels{"<7d","7–30d","30–90d","90–365d","1–3y","3y+","Unknown"};
    inline static const std::array<const char*,3> family_labels{"Images","Videos","Audio"};
public:
    explicit MediaAgeHeatmap(const QJsonObject& observed,QWidget* parent=nullptr,bool bars=false):QWidget(parent),bars_(bars){
        valid_=storage_profile_qt::parse(observed,profile_);setObjectName("storageAgeHeatmap");
        setMinimumSize(240,94);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setAccessibleName("Media age by last modification and family");
        QStringList description;
        if(valid_)for(std::size_t i=0;i<3;++i)for(std::size_t j=0;j<storage_profile::age_count;++j){
            const auto& c=profile_.ages[i][j];description<<QString::fromUtf8(family_labels[i])+" "+QString::fromUtf8(age_labels[j])+": "+files_label(c.files)+" files";
        }
        setAccessibleDescription(valid_?description.join("; "):QString("Not indexed"));
        setToolTip(bars_?"Stack height represents file count; colors match media composition. Age uses last modification time.":"Color intensity is logarithmic file count; age uses last modification time.");
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);
        if(!valid_){p.setPen(QColor("#655b5c"));p.drawText(rect(),Qt::AlignCenter,"Not indexed");return;}
        if(bars_){
            p.setRenderHint(QPainter::Antialiasing);
            auto f=font();f.setPixelSize(10);p.setFont(f);
            const qreal top=15,bottom=15,left=2,span=width()-4.,usable=height()-top-bottom;
            if(usable<=0||span<=0)return;
            std::array<quint64,storage_profile::age_count> totals{};quint64 maximum=0;
            for(std::size_t j=0;j<totals.size();++j){for(std::size_t i=0;i<3;++i)totals[j]+=profile_.ages[i][j].files;maximum=std::max(maximum,totals[j]);}
            const qreal step=span/static_cast<qreal>(totals.size());
            const std::array<const char*,7> labels{"<7d","7–30","30–90","90–365","1–3y","3y+","?"};
            p.setPen(QColor("#655b5c"));
            for(std::size_t j=0;j<totals.size();++j){
                const qreal x=left+static_cast<qreal>(j)*step,bar_width=qMin<qreal>(32,step*.65);qreal y=top+usable;
                p.setPen(QColor("#655b5c"));p.drawText(QRectF(x,top+usable,step,bottom),Qt::AlignCenter,QString::fromUtf8(labels[j]));
                const qreal total_height=maximum?usable*static_cast<qreal>(totals[j])/static_cast<qreal>(maximum):0;
                for(std::size_t i=0;i<3;++i){const qreal h=totals[j]?total_height*static_cast<qreal>(profile_.ages[i][j].files)/static_cast<qreal>(totals[j]):0;
                    const QRectF cell(x+(step-bar_width)/2,y-h,bar_width,h);cells_[i][j]=cell;
                    if(h>0)p.fillRect(cell,storage_charts::media_category_colors[i]);y-=h;}
                p.setPen(QColor("#30292a"));p.drawText(QRectF(x,0,step,top),Qt::AlignCenter,compact_count(totals[j]));
            }
            return;
        }
        auto chart_font=font();chart_font.setPixelSize(10);p.setFont(chart_font);
        const double label=43,top=15,footer=13;
        const auto w=(width()-label-2)/static_cast<double>(storage_profile::age_count),h=(height()-top-footer)/3.0;
        if(w<=0||h<=0)return;
        quint64 maximum=0;
        for(const auto& row:profile_.ages)for(const auto& value:row)maximum=std::max(maximum,static_cast<quint64>(value.files));
        p.setPen(QColor("#655b5c"));
        for(std::size_t j=0;j<storage_profile::age_count;++j){
            const QRectF title(label+static_cast<double>(j)*w,0,w,top);
            const std::array<const char*,7> short_labels{"<7d","7–30","30–90","90–365","1–3y","3y+","?"};
            p.drawText(title,Qt::AlignCenter,QString::fromUtf8(w>=47?age_labels[j]:short_labels[j]));
        }
        for(std::size_t i=0;i<3;++i){
            const auto y=top+static_cast<double>(i)*h;p.setPen(QColor("#30292a"));p.drawText(QRectF(0,y,label-3,h),Qt::AlignLeft|Qt::AlignVCenter,QString::fromLatin1(family_labels[i]));
            for(std::size_t j=0;j<storage_profile::age_count;++j){
                const auto& value=profile_.ages[i][j];
                const double strength=maximum?std::log1p(static_cast<double>(value.files))/std::log1p(static_cast<double>(maximum)):0.0;
                const auto cell=QRectF(label+static_cast<double>(j)*w,y,w,h).adjusted(1,1,-1,-1);cells_[i][j]=cell;
                p.fillRect(cell,tint(strength));
                if(w>22&&h>11){p.setPen(strength>.65?QColor(Qt::white):QColor("#30292a"));const auto full=files_label(value.files);
                    p.drawText(cell,Qt::AlignCenter,p.fontMetrics().horizontalAdvance(full)<=w-4?full:compact_count(value.files));}
            }
        }
        p.setPen(QColor("#655b5c"));p.drawText(QRectF(label,height()-footer,width()-label,footer),Qt::AlignLeft|Qt::AlignVCenter,"Files · log intensity");
    }
    bool event(QEvent* e)override{
        if(e->type()==QEvent::ToolTip){auto* h=static_cast<QHelpEvent*>(e);
            if(valid_)for(std::size_t i=0;i<3;++i)for(std::size_t j=0;j<storage_profile::age_count;++j)if(cells_[i][j].contains(h->pos())){
                const auto& row=profile_.ages[i][j];QToolTip::showText(h->globalPos(),QString::fromLatin1(family_labels[i])+" · "+QString::fromUtf8(age_labels[j])+" · "+files_label(row.files)+" files · "+bytes_label(row.bytes),this);return true;}
            QToolTip::hideText();return true;
        }
        return QWidget::event(e);
    }
};
}
