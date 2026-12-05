#include "home.hpp"
#include "../components/icons.hpp"
#include "../components/storage_charts.hpp"
#include "../services/quick_scan.hpp"
#include "../services/dashboard_evidence_qt.hpp"
#include "../services/dashboard_panels_qt.hpp"
#include "../services/dashboard_charts_qt.hpp"
#include "../services/dashboard_history_qt.hpp"
#include <QSaveFile>
#ifdef MEDIA_DASHBOARD_QUALIFICATION
#include <QTemporaryDir>
#ifdef Q_OS_WIN
#include <winioctl.h>
#endif
#endif
#include <QMouseEvent>
#include <array>
#include <algorithm>
#include <vector>
#include <QDateTime>
#include <QJsonDocument>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <limits>
#include <utility>

namespace {

QString bytes_text(qint64 bytes){
    if(bytes<0)return QStringLiteral("Unavailable");
    double value=static_cast<double>(bytes);
    const QStringList units{"B","KiB","MiB","GiB","TiB","PiB"};
    qsizetype i=0;
    while(value>=1024&&i+1<units.size()){value/=1024;++i;}
    return QString::number(value,'f',i?1:0)+" "+units[i];
}
QString count_text(qint64 n){return QLocale(QLocale::English,QLocale::UnitedStates).toString(n);}
QLabel* plain_label(const QString& text,const QString& name={}){
    auto* label=new QLabel(text);label->setTextFormat(Qt::PlainText);label->setObjectName(name);return label;
}
QString access_folder_name(const QString& folder){
    const std::array<std::pair<QStandardPaths::StandardLocation,const char*>,4> names{{
        {QStandardPaths::PicturesLocation,"Pictures"},{QStandardPaths::MoviesLocation,"Videos"},
        {QStandardPaths::MusicLocation,"Music"},{QStandardPaths::DownloadLocation,"Downloads"}}};
    QStringList matches;
    for(const auto& [kind,label]:names){
        const auto path=QDir::cleanPath(QDir::fromNativeSeparators(QStandardPaths::writableLocation(kind)));
        if(path.compare(folder,Qt::CaseInsensitive)==0)matches<<QString::fromLatin1(label);
    }
    if(folder.size()==3)return "Local volume ("+folder.left(2)+")";
    return matches.isEmpty()?QFileInfo(folder).fileName():matches.join(" / ");
}
class AccessFolderChoice final:public QCheckBox{
public:
    using QCheckBox::QCheckBox;
protected:
    bool hitButton(const QPoint& position)const override{return rect().contains(position);}
};
class AccessFolderCard final:public QFrame{
    QCheckBox* choice_{};
    QLabel* path_label_{};
    QString native_path_;
    QString title_;
public:
    AccessFolderCard(const QString& folder,bool selected,QWidget* owner=nullptr):QFrame(owner){
        setObjectName("accessFolderCard");
        auto* content_layout=new QHBoxLayout(this);content_layout->setContentsMargins(12,6,12,6);content_layout->setSpacing(8);
        const auto title=access_folder_name(folder);
        title_=title;
        const auto native_path=QDir::toNativeSeparators(folder);
        native_path_=native_path;
        choice_=new AccessFolderChoice(title,this);choice_->setObjectName("accessFolderChoice");
        choice_->setAccessibleName(title);choice_->setAccessibleDescription(native_path);
        choice_->setChecked(selected);
        content_layout->addWidget(choice_,1);
        path_label_=plain_label(fontMetrics().elidedText(native_path,Qt::ElideMiddle,210),"accessFolderPath");
        path_label_->setToolTip(native_path);
        path_label_->setAttribute(Qt::WA_TransparentForMouseEvents);
        path_label_->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        path_label_->setFixedWidth(210);
        content_layout->addWidget(path_label_);
        setToolTip(native_path);
        setCursor(Qt::PointingHandCursor);
        connect(choice_,&QCheckBox::toggled,this,[this](bool checked){
            setProperty("selected",checked);style()->unpolish(this);style()->polish(this);update();
        });
        setProperty("selected",selected);
#ifdef Q_OS_WIN
        setEnabled(quick_scan::fixed_path(folder)&&!quick_scan::root_identity(folder).isEmpty());
#else
        setEnabled(false);
#endif
        if(!isEnabled()){
            choice_->setChecked(false);setCursor(Qt::ArrowCursor);
            setToolTip("This location is unavailable or cannot be safely verified on a supported local volume.");
        }
    }
    QCheckBox* choice()const{return choice_;}
    void set_compact(bool compact){
        const int width=compact?125:210;
        path_label_->setFixedWidth(width);
        path_label_->setText(fontMetrics().elidedText(native_path_,Qt::ElideMiddle,width));
        choice_->setText(fontMetrics().elidedText(title_,Qt::ElideRight,compact?150:450));
    }
protected:
    void mouseReleaseEvent(QMouseEvent* event)override{
        if(isEnabled()&&event->button()==Qt::LeftButton&&rect().contains(event->position().toPoint())){
            choice_->setFocus(Qt::MouseFocusReason);choice_->toggle();event->accept();return;
        }
        QFrame::mouseReleaseEvent(event);
    }
};
class AccessPanel final:public QWidget{
    QList<AccessFolderCard*> cards_;
public:
    QList<QCheckBox*> checks;
    QStringList paths;
    QCheckBox* automatic_choice{};
    QPushButton* revoke_button{};
    QPushButton* allow_button{};
    QLabel* status{};
    std::function<void(const QStringList&,bool)> on_save;
    std::function<void()> on_revoke;
    AccessPanel(const QStringList& candidates,const QStringList& approved,bool automatic_enabled,QWidget* owner=nullptr):QWidget(owner){
        setObjectName("settingsPrivacy");
        auto* content_layout=new QVBoxLayout(this);content_layout->setContentsMargins(0,0,0,0);content_layout->setSpacing(9);
        auto* folders=new QGridLayout;folders->setContentsMargins(0,0,0,0);folders->setSpacing(4);
        const auto append=[this,folders](const QString& folder,bool selected){
            if(paths.contains(folder,Qt::CaseInsensitive))return;
            auto* card=new AccessFolderCard(folder,selected,this);
            cards_<<card;checks<<card->choice();paths<<folder;
            const int columns=paths.size()>8?2:1;
            for(int i=0;i<cards_.size();++i){
                folders->removeWidget(cards_[i]);
                cards_[i]->set_compact(columns==2);
                folders->addWidget(cards_[i],i/columns,i%columns);
            }
            connect(card->choice(),&QCheckBox::toggled,this,[this]{
                if(!allow_button)return;
                qsizetype count=0;
                for(const auto* check:checks)if(check->isEnabled()&&check->isChecked())++count;
                allow_button->setEnabled(count>0&&count<=quick_scan_authority::max_roots);
            });
        };
        for(const auto& folder:candidates)append(folder,approved.contains(folder,Qt::CaseInsensitive));
        content_layout->addLayout(folders);
        auto* actions=new QHBoxLayout;
        auto* add_folder=new QPushButton("Add folder");add_folder->setObjectName("accessAddFolder");
        actions->addWidget(add_folder);actions->addStretch();content_layout->addLayout(actions);
        connect(add_folder,&QPushButton::clicked,this,[this,append]{
            const auto selected=QFileDialog::getExistingDirectory(this,"Choose local folder");
            if(selected.isEmpty())return;
            const auto folder=QDir::cleanPath(QDir::fromNativeSeparators(selected));
#ifdef Q_OS_WIN
            if(quick_scan::root_identity(folder).isEmpty()){
                status->setText("This location cannot be safely verified.");return;
            }
#endif
            if(paths.contains(folder,Qt::CaseInsensitive)){
                for(qsizetype i=0;i<paths.size();++i)if(paths[i].compare(folder,Qt::CaseInsensitive)==0)checks[i]->setChecked(true);
                return;
            }
            append(folder,false);checks.last()->setChecked(true);
        });
        automatic_choice=new QCheckBox("Include automatic media content analysis",this);
        automatic_choice->setToolTip("Read media contents in approved folders to calculate quality, integrity and similarity. Files are never modified.");
        automatic_choice->setObjectName("automaticScanConsent");
        automatic_choice->setChecked(automatic_enabled);
        content_layout->addWidget(automatic_choice);
        automatic_choice->hide(); // Content review is separate from Home inventory.
        content_layout->addStretch();
        auto* footer=new QHBoxLayout;footer->setSpacing(8);
        revoke_button=new QPushButton("Revoke access");revoke_button->setObjectName("accessRevoke");
        revoke_button->setAccessibleDescription("Revoke folder access and clear Quick Scan results");
        footer->addWidget(revoke_button);
        footer->addStretch();
        allow_button=new QPushButton("Save access");allow_button->setObjectName("accessAllow");
        allow_button->setProperty("role","primary");footer->addWidget(allow_button);
        content_layout->addLayout(footer);
        status=plain_label(QString(),"accessStatus");content_layout->addWidget(status);
        connect(revoke_button,&QPushButton::clicked,this,[this]{if(on_revoke)on_revoke();});
        connect(allow_button,&QPushButton::clicked,this,[this]{if(on_save)on_save(selected_folders(),automatic_choice->isChecked());});
        allow_button->setEnabled(!selected_folders().isEmpty()&&selected_folders().size()<=quick_scan_authority::max_roots);
    }
    QStringList selected_folders()const{
        QStringList selected;
        for(qsizetype i=0;i<checks.size();++i)if(checks[i]->isEnabled()&&checks[i]->isChecked())selected<<paths[i];
        return selected;
    }
};
QString drive_name(const QJsonObject& volume){
    auto name=volume.value("label").toString();
    if(name.isEmpty())name="Local disk";
    return name+" ("+volume.value("root").toString().left(2)+")";
}
void clear_layout(QLayout* target){
    while(auto* item=target->takeAt(0)){
        if(auto* child_layout=item->layout())clear_layout(child_layout);
        if(auto* widget=item->widget())delete widget;
        delete item;
    }
}
QFrame* dashboard_card(const QString& name,QVBoxLayout*& content_layout){
    auto* card=new QFrame;card->setObjectName(name);
    card->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    content_layout=new QVBoxLayout(card);content_layout->setContentsMargins(8,5,8,5);content_layout->setSpacing(3);
    return card;
}
void section_heading(QVBoxLayout* content_layout,const QString& title,DesktopGlyph icon){
    auto* line=new QHBoxLayout;line->setSpacing(8);
    auto* glyph=new QLabel;glyph->setPixmap(desktop_icon(icon,QColor("#771719")).pixmap(17,17));
    line->addWidget(glyph);line->addWidget(plain_label(title,"storageSection"),1);content_layout->addLayout(line);
}
QFrame* folder_footprint_card(const QJsonObject& observed,const dashboard_evidence_qt::Summary& summary,const std::function<void(const QString&)>& open,const QString& selected){
    QVBoxLayout* layout{};auto* card=dashboard_card("storagePanel",layout);card->setObjectName("storageDirectoryFootprint");card->setProperty("dashboardPanel",6);
    section_heading(layout,"Directory footprint",DesktopGlyph::Folder);
    const auto roots=observed.value("root_footprint").toObject();
    auto* folders=new QComboBox;folders->setObjectName("storageDirectorySelection");
    folders->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);folders->setMinimumContentsLength(9);folders->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    auto* detail=new QLabel;detail->setObjectName("storageDirectoryTotals");detail->setMinimumWidth(0);detail->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    auto* navigate=new QPushButton("Open");navigate->setObjectName("storageDirectoryOpen");navigate->setToolTip("Open selected directory in Library");
    auto* children=new QTableWidget(0,3);children->setObjectName("storageDirectoryChildren");
    children->setHorizontalHeaderLabels({"Directory","Files","Media size"});
    children->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
    children->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);
    children->horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
    children->verticalHeader()->hide();children->setEditTriggers(QAbstractItemView::NoEditTriggers);
    children->setSelectionBehavior(QAbstractItemView::SelectRows);children->setSelectionMode(QAbstractItemView::SingleSelection);
    children->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);children->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);children->setMinimumHeight(30);children->verticalHeader()->setMinimumSectionSize(14);children->verticalHeader()->setDefaultSectionSize(16);children->horizontalHeader()->hide();
    QHash<QString,QJsonObject> values;
    for(auto it=roots.begin();it!=roots.end();++it){
        directory_footprint::Tree tree;if(!directory_footprint::parse(it.value().toObject(),tree))continue;
        for(const auto& node:tree.nodes){
            const auto full=it.key()+(node.path.isEmpty()?QString():(it.key().endsWith('/')?QString():QString("/"))+node.path);
            storage_profile::Count sum;bool valid=true;for(const auto& count:node.counts)valid=valid&&sum.merge(count);
            if(!valid)continue;
            QString parent;
            if(node.parent>=0){const auto relative=tree.nodes[static_cast<std::size_t>(node.parent)].path;parent=it.key()+(relative.isEmpty()?QString():(it.key().endsWith('/')?QString():QString("/"))+relative);}
            values.insert(full,QJsonObject{{"files",static_cast<qint64>(sum.files)},{"bytes",static_cast<qint64>(sum.bytes)},{"parent",parent},{"truncated",node.truncated},{"complete",it.value().toObject().value("complete")}});
            folders->addItem(QDir::toNativeSeparators(full),full);
        }
    }
    std::vector<std::pair<QString,storage_profile::Count>> ranked;
    for(auto it=summary.folders.cbegin();it!=summary.folders.cend();++it)ranked.emplace_back(it.key(),it.value());
    const auto order=[](const auto& lhs,const auto& rhs){return lhs.second.bytes==rhs.second.bytes?lhs.first<rhs.first:lhs.second.bytes>rhs.second.bytes;};
    const auto top=std::min<std::size_t>(128,ranked.size());
    std::partial_sort(ranked.begin(),ranked.begin()+static_cast<std::ptrdiff_t>(top),ranked.end(),order);ranked.resize(top);
    for(const auto& [path,counts]:ranked)if(!values.contains(path)){
        values.insert(path,QJsonObject{{"files",static_cast<qint64>(counts.files)},{"bytes",static_cast<qint64>(counts.bytes)},
            {"parent",summary.parents.value(path)},{"truncated",false},{"complete",false}});
        folders->addItem(QDir::toNativeSeparators(path),path);
    }
    auto* selection_row=new QHBoxLayout;selection_row->addWidget(folders,1);selection_row->addWidget(navigate);layout->addLayout(selection_row);layout->addWidget(detail);layout->addWidget(children,1);
    const auto refresh=[=]{
        const auto full=folders->currentData().toString();const auto v=values.value(full);
        navigate->setEnabled(open&&!full.isEmpty());
        detail->setText(v.isEmpty()?QString("Not indexed"):count_text(v.value("files").toInteger())+" files · "+bytes_text(v.value("bytes").toInteger())+
            (v.value("truncated").toBool()?" · Directory list capped":"")+(v.value("complete").toBool()?"":" · Partial scan"));
        children->setRowCount(0);
        QStringList names;for(auto i=values.cbegin();i!=values.cend();++i)if(i.value().value("parent").toString()==full&&!full.isEmpty())names<<i.key();
        std::sort(names.begin(),names.end(),[&](const QString& x,const QString& y){return values.value(x).value("bytes").toInteger()>values.value(y).value("bytes").toInteger();});
        const int limit=qMin(3,static_cast<int>(names.size()));
        for(int i=0;i<limit;++i){
            const auto child=values.value(names[i]);children->insertRow(i);auto* item=new QTableWidgetItem(QFileInfo(names[i]).fileName());item->setData(Qt::UserRole,names[i]);
            children->setItem(i,0,item);
            auto* rank_bar=new QProgressBar;rank_bar->setObjectName("dashboardFolderRank");rank_bar->setRange(0,1000);rank_bar->setTextVisible(false);rank_bar->setFixedHeight(7);
            const auto maximum=values.value(names.front()).value("bytes").toInteger();
            rank_bar->setValue(maximum>0?qRound(1000.*static_cast<double>(child.value("bytes").toInteger())/static_cast<double>(maximum)):0);
            rank_bar->setToolTip(count_text(child.value("files").toInteger())+" files");children->setCellWidget(i,1,rank_bar);
            children->setItem(i,2,new QTableWidgetItem(bytes_text(child.value("bytes").toInteger())));
        }
        if(names.size()>limit)detail->setText(detail->text()+" · Select other folders above");
        detail->setToolTip(detail->text());
    };
    QObject::connect(folders,qOverload<int>(&QComboBox::currentIndexChanged),card,[refresh](int){refresh();});
    QObject::connect(children,&QTableWidget::cellDoubleClicked,card,[=](int row,int){auto* item=children->item(row,0);if(item)folders->setCurrentIndex(folders->findData(item->data(Qt::UserRole)));});
    QObject::connect(navigate,&QPushButton::clicked,card,[=]{if(open)open(folders->currentData().toString());});
    const auto choice=folders->findData(selected);
    if(choice>=0)folders->setCurrentIndex(choice);
    else{
        int best=-1;qint64 largest=-1;
        for(int i=0;i<folders->count();++i){const auto folder=values.value(folders->itemData(i).toString());
            const auto bytes=folder.value("bytes").toInteger();if(folder.value("parent").toString().isEmpty()&&bytes>largest){best=i;largest=bytes;}}
        if(best>=0)folders->setCurrentIndex(best);
    }
    refresh();return card;
}
// Metadata-only panels: all values come from the validated scan snapshot.
struct DashboardRank {QString name,path; qint64 bytes{},files{}; bool complete{};};
bool dashboard_totals(const QJsonObject& record,qint64& bytes,qint64& files){
    const auto types=record.value("types").toArray();if(types.size()!=3)return false;
    bytes=0;files=0;
    for(const auto& item:types){
        const auto row=item.toObject();const auto n=row.value("files").toInteger(-1),b=row.value("bytes").toInteger(-1);
        if(n<0||b<0||n>std::numeric_limits<qint64>::max()-files||b>std::numeric_limits<qint64>::max()-bytes)return false;
        files+=n;bytes+=b;
    }
    return true;
}
QFrame* ranking_panel(const QString& title,const QString& object_name,int id,std::vector<DashboardRank> rows,
    bool roots,const std::function<void(const QString&)>& activate){
    QVBoxLayout* column{};auto* frame=dashboard_card(object_name,column);frame->setProperty("dashboardPanel",id);
    section_heading(column,title,roots?DesktopGlyph::Folder:DesktopGlyph::Files);
    if(!roots)std::sort(rows.begin(),rows.end(),[](const DashboardRank& lhs,const DashboardRank& rhs){return lhs.bytes==rhs.bytes?lhs.path<rhs.path:lhs.bytes>rhs.bytes;});
    else std::stable_sort(rows.begin(),rows.end(),[](const DashboardRank& lhs,const DashboardRank& rhs){return lhs.bytes>rhs.bytes;});
    auto* table=new QGridLayout;table->setContentsMargins(0,0,0,0);table->setHorizontalSpacing(6);table->setVerticalSpacing(2);
    table->setColumnStretch(0,4);table->setColumnStretch(1,2);
    table->addWidget(plain_label(roots?"Approved location":"Location","storageSubtle"),0,0);
    table->addWidget(plain_label("Media size","storageSubtle"),0,1,Qt::AlignRight);
    table->addWidget(plain_label(roots?"Files":"Share","storageSubtle"),0,2,Qt::AlignRight);
    if(roots)table->addWidget(plain_label("Coverage","storageSubtle"),0,3,Qt::AlignRight);
    long double observed_bytes=0;
    for(const auto& entry:rows)if(entry.bytes>=0)observed_bytes+=static_cast<long double>(entry.bytes);
    const auto limit=std::min<std::size_t>(3,rows.size());
    for(std::size_t i=0;i<limit;++i){
        const auto& entry=rows[i];const int r=static_cast<int>(i)+1;
        auto* button=new QPushButton(entry.name);button->setObjectName("dashboardRankLocation");button->setFlat(true);
        button->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);button->setMinimumWidth(0);button->setMaximumHeight(22);
        button->setToolTip(entry.path+(entry.complete?" · Complete":" · Partial or pending"));button->setEnabled(static_cast<bool>(activate));
        QObject::connect(button,&QPushButton::clicked,frame,[activate,path=entry.path]{if(activate)activate(path);});
        table->addWidget(button,r,0);
        table->addWidget(plain_label(entry.bytes<0?QString("—"):bytes_text(entry.bytes),"storageLegendValue"),r,1,Qt::AlignRight);
        const auto last=roots?(entry.files<0?QString("—"):count_text(entry.files)):
            (entry.bytes>=0&&observed_bytes>0?QString::number(static_cast<double>(100.L*static_cast<long double>(entry.bytes)/observed_bytes),'f',1)+"%":QString("—"));
        auto* share=plain_label(last,"storageSubtle");
        share->setToolTip(roots?"Observed media file count":"Share of observed media bytes across listed volumes, not whole-disk usage.");
        table->addWidget(share,r,2,Qt::AlignRight);
        if(roots)table->addWidget(plain_label(entry.complete?"Complete":entry.bytes>=0?"Partial":"Pending","storageSubtle"),r,3,Qt::AlignRight);
    }
    if(rows.empty())table->addWidget(plain_label("Awaiting scan data","storageSubtle"),1,0,1,roots?4:3);
    column->addLayout(table);column->addStretch(1);
    if(rows.size()>limit){auto* note=plain_label(QString("%1 additional locations").arg(static_cast<qulonglong>(rows.size()-limit)),"storageSubtle");
        QStringList names;for(const auto& entry:rows)names<<entry.path+" · "+(entry.bytes<0?QString("Pending"):bytes_text(entry.bytes));note->setToolTip(names.join("\n"));column->addWidget(note);}
    return frame;
}
QFrame* hotspots_panel(const QJsonObject& observed,const std::function<void(const QString&)>& open){
    struct Spot{QString path;qint64 bytes{},files{};};
    std::vector<Spot> spots;
    const auto roots=observed.value("root_footprint").toObject();
    for(auto it=roots.begin();it!=roots.end();++it){
        directory_footprint::Tree tree;if(!directory_footprint::parse(it.value().toObject(),tree))continue;
        // Rank immediate children of each approved root. Ancestor and
        // descendant totals must never be added as independent space usage.
        for(const auto& node:tree.nodes){
            if(node.parent!=0||node.path.isEmpty())continue;
            storage_profile::Count total;bool valid=true;for(const auto& count:node.counts)valid=valid&&total.merge(count);
            if(!valid||total.bytes>static_cast<quint64>(std::numeric_limits<qint64>::max())||total.files>static_cast<quint64>(std::numeric_limits<qint64>::max()))continue;
            const auto full=it.key()+(it.key().endsWith('/')?QString():QString("/"))+node.path;
            spots.push_back({full,static_cast<qint64>(total.bytes),static_cast<qint64>(total.files)});
        }
    }
    std::sort(spots.begin(),spots.end(),[](const Spot& lhs,const Spot& rhs){return lhs.bytes==rhs.bytes?lhs.path<rhs.path:lhs.bytes>rhs.bytes;});
    QVBoxLayout* column{};auto* frame=dashboard_card("storageSpaceHotspots",column);frame->setProperty("dashboardPanel",7);
    section_heading(column,"Space hotspots",DesktopGlyph::Folder);
    auto* grid=new QGridLayout;grid->setContentsMargins(0,0,0,0);grid->setHorizontalSpacing(5);grid->setVerticalSpacing(2);
    grid->setColumnStretch(0,3);grid->setColumnStretch(1,3);
    const auto limit=std::min<std::size_t>(4,spots.size());
    const auto maximum=spots.empty()?qint64{}:spots.front().bytes;
    for(std::size_t i=0;i<limit;++i){
        const auto& spot=spots[i];const int r=static_cast<int>(i);
        auto* name=new QPushButton(QFileInfo(spot.path).fileName());name->setObjectName("dashboardRankLocation");name->setFlat(true);
        name->setMinimumWidth(0);name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);name->setMaximumHeight(22);
        name->setToolTip(spot.path+" · "+count_text(spot.files)+" files");QObject::connect(name,&QPushButton::clicked,frame,[open,path=spot.path]{if(open)open(path);});
        auto* bar=new QProgressBar;bar->setObjectName("dashboardFolderRank");bar->setRange(0,1000);bar->setTextVisible(false);bar->setFixedHeight(8);
        bar->setValue(maximum?qRound(1000.*static_cast<double>(spot.bytes)/static_cast<double>(maximum)):0);bar->setToolTip(spot.path+" · "+bytes_text(spot.bytes));
        grid->addWidget(name,r,0);grid->addWidget(bar,r,1);grid->addWidget(plain_label(bytes_text(spot.bytes),"storageLegendValue"),r,2,Qt::AlignRight);
    }
    if(spots.empty())grid->addWidget(plain_label("No indexed subfolders","storageSubtle"),0,0,1,3);
    column->addLayout(grid,1);frame->setToolTip("Largest observed immediate subfolders of approved roots; partial directory inventory may omit locations.");return frame;
}
bool valid_types(const QJsonArray& types){
    if(types.size()!=3)return false;
    qint64 observed_count=0;
    for(const auto& entry:types){
        const auto item=entry.toObject();
        const auto files=item.value("files").toInteger(-1),bytes=item.value("bytes").toInteger(-1);
        if(files<0||files>2000000||bytes<0||observed_count>2000000-files)return false;
        observed_count+=files;
    }
    return true;
}
}
HomePage::HomePage(QWidget* parent):QWidget(parent),
    deep_(std::make_unique<dashboard_evidence_qt::Controller>()),deep_state_(std::make_unique<dashboard_evidence_qt::State>()){
    setObjectName("homePage");
    const auto saved=quick_scan_authority::load().value("roots").toObject();
    for(const auto& path:saved.keys())
        if(!approved_.contains(path,Qt::CaseInsensitive))approved_<<path;
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(14,10,14,8);layout->setSpacing(7);
    auto* top=new QHBoxLayout;
    heading_=plain_label("All Storage","pageTitle");top->addWidget(heading_);top->addStretch();
    scan_status_=plain_label(QString(),"homeScanStatus");scan_status_->setMaximumWidth(190);top->addWidget(scan_status_);
    cancel_=new QPushButton("Stop");cancel_->setObjectName("homeCancelScan");cancel_->hide();
    cancel_->setToolTip("Stop automatic scanning for this session");
    top->addWidget(cancel_);layout->addLayout(top);
    auto* content=new QWidget;content->setObjectName("homeStorageContent");
    devices_layout_=new QVBoxLayout(content);devices_layout_->setContentsMargins(0,0,0,0);devices_layout_->setSpacing(7);
    layout->addWidget(content,1);
    connect(cancel_,&QPushButton::clicked,this,[this]{
        scans_paused_=true;automatic_cycle_=false;startup_scan_.stop();rescan_.stop();
        const bool stopped=stop_scan();clear_deep(false);render();
        scan_status_->setText(stopped?"Automatic scanning stopped":"Stopping scan; termination not confirmed");
    });
    connect(&task_,&QProcess::started,this,[this]{
        if(mode_=="scan"){
            if(request_.isEmpty()||task_.write(request_)!=request_.size()){discarded_=true;task_.kill();}
            request_.fill(0);request_.clear();
        }
        task_.closeWriteChannel();
    });
    connect(&task_,&QProcess::readyReadStandardOutput,this,[this]{
        const auto chunk=task_.readAllStandardOutput();
        if(output_.size()+chunk.size()>256*1024){discarded_=true;task_.kill();scan_status_->setText("Response exceeded limit");return;}
        output_+=chunk;
    });
    connect(&task_,&QProcess::readyReadStandardError,this,[this]{
        const auto chunk=task_.readAllStandardError();
        scan_lines_.feed(std::string_view(chunk.constData(),static_cast<std::size_t>(chunk.size())),[this](bool snapshot,std::string_view payload){
            if(mode_!="scan"||discarded_||!quick_scan_authority::live(scan_generation_,scan_run_))return;
            const QByteArray bytes(payload.data(),static_cast<qsizetype>(payload.size()));
            if(!snapshot){
                bool ok=false;const auto count=bytes.toULongLong(&ok);
                const auto last=task_.property("scanVisited").toULongLong();
                if(ok&&count>=last&&count<=2000000){
                    task_.setProperty("scanVisited",QVariant::fromValue(count));
                    scan_status_->setText("Scanning · "+count_text(static_cast<qint64>(count))+" entries");
                }
                return;
            }
            const auto report=QJsonDocument::fromJson(bytes).object();
            if(!report.value("complete").isBool()||report.value("complete").toBool()||!validate_scan_report(report))return;
            const auto roots=report.value("root_footprint").toObject();
            const auto previous=scan_result_.value("run_id").toString()==scan_run_?scan_result_.value("root_footprint").toObject():QJsonObject{};
            if(roots.isEmpty()||roots.size()<=previous.size())return;
            for(auto it=previous.begin();it!=previous.end();++it)if(roots.value(it.key())!=it.value())return;
            const auto volumes=report.value("volumes").toObject();
            for(auto it=volumes.begin();it!=volumes.end();++it)if(it.value().toObject().value("complete").toBool())return;
            if(!quick_scan_authority::live(scan_generation_,scan_run_))return;
            scan_result_=report;last_scan_time_="In progress";render();
            scan_status_->setText("Scanning · "+QString::number(roots.size())+" / "+QString::number(scan_requested_roots_.size())+" roots");
        });
    });
    timeout_.setSingleShot(true);
    connect(&timeout_,&QTimer::timeout,this,[this]{discarded_=true;task_.kill();
        if(mode_=="scan")scan_status_->setText("Quick Scan reached its time limit");
        else scan_status_->setText("Storage request timed out; displayed values may be stale");});
    connect(&task_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
        finish(code==0&&status==QProcess::NormalExit);
    });
    connect(&task_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)finish(false);
    });
    access_monitor_.setInterval(1000);
    connect(&access_monitor_,&QTimer::timeout,this,[this]{
        if(!deep_generation_.isEmpty()&&!quick_scan_authority::content_active(deep_generation_)){clear_deep(true);automatic_cycle_=false;rescan_.stop();render();}
        if(scan_generation_.isEmpty()||(!busy()&&scan_result_.isEmpty()))return;
        if(!quick_scan_authority::active(scan_generation_)){
            const bool stopped=stop_scan();
            clear_scan_results();approved_.clear();scan_generation_.clear();scan_run_.clear();render();
            scan_status_->setText(stopped?"Scan access revoked":"Stopping scan; termination not confirmed");
        }
    });
    access_monitor_.start();
    startup_scan_.setSingleShot(true);
    connect(&startup_scan_,&QTimer::timeout,this,[this]{
        if(scans_paused_||!quick_scan_authority::automatic(quick_scan_authority::load()))return;
        if(busy()||deep_->busy()){startup_scan_.start(500);return;}
        automatic_cycle_=true;scan_authorized(true);
        if(!busy())finish_automatic_cycle();
    });
    rescan_.setSingleShot(true);rescan_.setInterval(15*60*1000);
    connect(&rescan_,&QTimer::timeout,this,[this]{queue_automatic_scan();});
    device_monitor_.setInterval(10000);
    connect(&device_monitor_,&QTimer::timeout,this,[this]{if(isVisible()&&!busy()&&!deep_->busy()&&!automatic_cycle_)launch("storage",{"--storage-overview"});});
    render();
}
HomePage::~HomePage(){
    ++deep_serial_;deep_->cancel();
    QObject::disconnect(&task_,nullptr,this,nullptr);
    if(mode_=="scan")quick_scan_authority::release(scan_run_);
    if(task_.state()!=QProcess::NotRunning){task_.kill();task_.waitForFinished(1000);}
}
bool HomePage::busy()const{return task_.state()!=QProcess::NotRunning;}
void HomePage::launch(const QString& mode,const QStringList& arguments){
    if(busy())return;
    mode_=mode;discarded_=false;output_.clear();cancel_->setVisible(mode=="scan");
    scan_lines_.reset();task_.setProperty("scanVisited",QVariant::fromValue<qulonglong>(0));
    task_.setStandardErrorFile(QString());
    timeout_.start(mode=="scan"?75000:12000);
    task_.start(QCoreApplication::applicationFilePath(),arguments);
}
void HomePage::refresh(){
    if(busy())return;
    scan_status_->setText("Reading storage information...");
    launch("storage",{"--storage-overview"});
}
void HomePage::first_launch(){
    automatic_started_=true;device_monitor_.start();
    queue_automatic_scan();
}
void HomePage::configure(bool first){
    Q_UNUSED(first);
    startup_scan_.stop();
    if(open_access_)open_access_();
}
QWidget* HomePage::create_access_panel(QWidget* parent){
    auto candidates=quick_scan::locations();
    for(const auto& path:approved_)if(!candidates.contains(path,Qt::CaseInsensitive))candidates<<path;
#ifdef Q_OS_WIN
    for(const auto& item:quick_scan::devices()){
        const auto root=item.toObject().value("root").toString();
        if(quick_scan::fixed_path(root)&&!candidates.contains(root,Qt::CaseInsensitive))candidates<<root;
    }
#endif
    const auto current_grant=quick_scan_authority::load();
    auto* panel=new AccessPanel(candidates,approved_,quick_scan_authority::content_analysis(current_grant),parent);
    panel->on_save=[this,panel](const QStringList& selected,bool automatic){
        save_access(selected,automatic);
        panel->status->setText(scan_status_->text().isEmpty()?"Access saved":scan_status_->text());
    };
    panel->on_revoke=[this,panel]{revoke();
        panel->status->setText(scan_status_->text().isEmpty()?"Access revoked":scan_status_->text());
    };
    access_panel_=panel;
    return panel;
}
void HomePage::save_access(const QStringList& selected,bool automatic){
    if(selected.size()>quick_scan_authority::max_roots){scan_status_->setText("Too many scan locations");return;}
    if(selected.isEmpty()){scan_status_->setText("Choose at least one location");return;}
    QJsonObject bound;
#ifdef Q_OS_WIN
    for(const auto& path:selected){
        const auto identity=quick_scan::root_identity(path);
        if(identity.isEmpty()){scan_status_->setText("Could not verify selected volume");return;}
        bound.insert(path,identity);
    }
#endif
    revoke();
    if(busy()&&mode_=="scan")return;
    if(!quick_scan_authority::load().isEmpty()){scan_status_->setText("Could not replace prior access safely");return;}
    if(!quick_scan_authority::save(bound,!quick_scan_authority::qualification_profile()||automatic,automatic)){scan_status_->setText("Access preferences could not be saved");return;}
    approved_=bound.keys();scans_paused_=false;
    if(access_panel_){
        auto* panel=static_cast<AccessPanel*>(access_panel_.data());
        for(qsizetype i=0;i<panel->checks.size();++i)
            panel->checks[i]->setChecked(approved_.contains(panel->paths[i],Qt::CaseInsensitive));
        panel->automatic_choice->setChecked(automatic);
    }
    scan_status_->clear();
    queue_automatic_scan();
}
bool HomePage::access_dialog_self_test(){
    const auto candidates=quick_scan::locations();
    AccessPanel first(candidates,{},false);
    if(first.objectName()!="settingsPrivacy"||!first.revoke_button||first.allow_button->text()!="Save access"||
        first.automatic_choice->isChecked()||first.checks.size()!=candidates.size())return false;
    QStringList eligible;
    for(qsizetype i=0;i<first.checks.size();++i){
        auto* choice=first.checks[i];
        if(choice->accessibleDescription()!=QDir::toNativeSeparators(candidates[i])||choice->isChecked())return false;
        if(choice->isEnabled()){eligible<<candidates[i];choice->click();}
    }
    if(first.selected_folders()!=eligible||first.allow_button->isEnabled()!=!eligible.isEmpty())return false;
    for(auto* choice:first.checks)if(choice->isEnabled())choice->click();
    if(first.allow_button->isEnabled()||!first.selected_folders().isEmpty())return false;
    AccessPanel manage(candidates,candidates,false);
    if(!manage.revoke_button||manage.allow_button->text()!="Save access"||manage.automatic_choice->isChecked())return false;
    for(const auto* choice:manage.checks)if(choice->isEnabled()!=choice->isChecked())return false;
    manage.automatic_choice->click();
    if(!manage.automatic_choice->isChecked())return false;
    const QJsonObject legacy{{"roots",QJsonObject{{"C:/Pictures","fixture"}}}};
    auto consent=legacy;consent["automatic"]=true;
    if(quick_scan_authority::automatic(legacy)||!quick_scan_authority::automatic(consent)||quick_scan_authority::content_analysis(consent))return false;
    consent["content_analysis"]=true;if(!quick_scan_authority::content_analysis(consent))return false;
    consent["automatic"]=false;
    if(quick_scan_authority::automatic(consent)||quick_scan_authority::content_analysis(consent))return false;
    consent["automatic"]=true;consent["roots"]=QJsonObject{};
    return !quick_scan_authority::automatic(consent);
}
bool HomePage::stop_scan(){
    if(!busy()||mode_!="scan")return true;
    discarded_=true;quick_scan_authority::release(scan_run_);request_.fill(0);request_.clear();
#ifdef Q_OS_WIN
    const auto name=quick_scan_process::job_name(scan_run_);
    quick_scan_process::Handle job(name.empty()?nullptr:OpenJobObjectW(JOB_OBJECT_TERMINATE|JOB_OBJECT_QUERY,FALSE,name.c_str()));
    const auto classifier_name=quick_scan_process::classifier_job_name(scan_run_);
    quick_scan_process::Handle classifier(classifier_name.empty()?nullptr:OpenJobObjectW(JOB_OBJECT_TERMINATE|JOB_OBJECT_QUERY,FALSE,classifier_name.c_str()));
    if(job.h)TerminateJobObject(job.h,4);
    if(classifier.h)TerminateJobObject(classifier.h,4);
#endif
    task_.kill();
    if(!task_.waitForFinished(3000)
#ifdef Q_OS_WIN
        ||!quick_scan_process::drain_job(job.h,1000)||!quick_scan_process::drain_job(classifier.h,1000)
#endif
        ){
        scan_status_->setText("Stopping scan; termination not confirmed");return false;
    }
    return true;
}
void HomePage::revoke(){
    scans_paused_=true;automatic_cycle_=false;startup_scan_.stop();rescan_.stop();
    clear_deep(true);
    const bool cleared=quick_scan_authority::clear();
    const bool stopped=stop_scan();
    approved_.clear();scan_generation_.clear();scan_run_.clear();clear_scan_results();output_.clear();
    if(cleared&&access_panel_){
        auto* panel=static_cast<AccessPanel*>(access_panel_.data());
        for(auto* check:panel->checks)check->setChecked(false);
        panel->automatic_choice->setChecked(false);
    }
    render();
    scan_status_->setText(!cleared?"Could not persist access revocation":!stopped?"Stopping scan; termination not confirmed":"");
}
void HomePage::queue_automatic_scan(){
    if(scans_paused_||approved_.isEmpty()||!quick_scan_authority::automatic(quick_scan_authority::load()))return;
    rescan_.stop();startup_scan_.start(300);
}
void HomePage::finish_automatic_cycle(){
    automatic_cycle_=false;update_deep_controls();
    if(automatic_started_&&!scans_paused_&&quick_scan_authority::automatic(quick_scan_authority::load()))rescan_.start();
}
void HomePage::scan(){
    // Legacy application callers only queue the same automatic route.
    if(approved_.isEmpty()){configure();return;}
    queue_automatic_scan();
}
void HomePage::scan_authorized(bool automatic){
    if(busy()||deep_->busy()||approved_.isEmpty())return;
    // Both paths use the same identity checks, short-lived lease and worker.
    // Automatic execution additionally requires explicit stored startup consent.
    const auto grant=quick_scan_authority::load();
    if(automatic&&!quick_scan_authority::automatic(grant))return;
    if(grant.isEmpty()){approved_.clear();clear_scan_results();render();return;}
    const auto bound=grant.value("roots").toObject();
    QStringList roots;
    bool unavailable=false;
    for(const auto& root:approved_){
#ifdef Q_OS_WIN
        if(!quick_scan::allowed(root,bound.keys())||!quick_scan::fixed_path(root)||
            bound.value(root).toString()!=quick_scan::root_identity(root)){
            unavailable=true;continue;
        }
#else
        Q_UNUSED(root);return;
#endif
        roots<<root;
    }
    if(roots.isEmpty()){clear_scan_results();render();scan_status_->setText("Approved locations unavailable");return;}
    // Collapse nested selected folders so a file is not counted twice.
    QStringList distinct;
    for(const auto& root:roots){
        bool nested=false;
        for(const auto& other:roots)
            if(root.compare(other,Qt::CaseInsensitive)!=0&&root.startsWith(other+(other.endsWith('/')?QString():QString("/")),Qt::CaseInsensitive)){nested=true;break;}
        if(!nested)distinct<<root;
    }
    if(busy()||quick_scan_authority::load()!=grant)return;
    const auto request=quick_scan_authority::request(grant,distinct);
    if(request.isEmpty()||!quick_scan_authority::issue(request)){scan_status_->setText("Could not issue scan permission");return;}
    scan_generation_=request.value("generation").toString();scan_run_=request.value("run_id").toString();
    scan_requested_roots_=distinct;
    request_=QJsonDocument(request).toJson(QJsonDocument::Compact);
    // Do not blank an existing, same-grant snapshot while the next pass
    // starts. Incoming authenticated root snapshots replace it normally.
    if(scan_result_.value("generation").toString()!=scan_generation_){scan_result_={};last_scan_time_.clear();}
    else if(!scan_result_.isEmpty())last_scan_time_="Previous scan · refreshing";
    render();scan_status_->setText("Scanning...");
    scan_status_->setToolTip(unavailable?"Scanning available approved locations":"Scanning approved locations");
    launch("scan",{"--quick-scan"});
}
bool HomePage::validate_scan_report(const QJsonObject& report) const{
        const auto volumes=report.value("volumes").toObject();
        bool valid=report.value("run_id").toString()==scan_run_&&report.value("generation").toString()==scan_generation_&&valid_types(report.value("types").toArray())&&report.value("complete").isBool()&&
            report.value("errors").toInteger(-1)>=0&&report.value("skipped").toInteger(-1)>=0&&
            report.value("large_files").toInteger(-1)>=0&&report.value("large_bytes").toInteger(-1)>=0&&quick_scan::valid_volume_distributions(report)&&storage_profile_qt::valid_volumes(report)&&storage_profile_qt::valid_footprints(report,scan_requested_roots_);
        for(auto it=volumes.begin();it!=volumes.end();++it){
            bool authorized=false;
            for(const auto& path:approved_)if(path.left(3).compare(it.key(),Qt::CaseInsensitive)==0){authorized=true;break;}
            valid=valid&&authorized&&!it.value().toObject().value("volume_id").toString().isEmpty()&&
#ifdef Q_OS_WIN
                it.value().toObject().value("volume_id").toString()==quick_scan::volume_key(it.key())&&
#endif

                valid_types(it.value().toObject().value("types").toArray())&&
                it.value().toObject().value("large_files").toInteger(-1)>=0&&
                it.value().toObject().value("large_bytes").toInteger(-1)>=0&&it.value().toObject().value("complete").isBool()&&quick_scan::valid_size_distribution(it.value().toObject());
        }
        if(!valid||!directory_footprint::valid(report.value("root_footprint").toObject()))return false;
#ifdef Q_OS_WIN
        const auto current_grant=quick_scan_authority::load();
        const auto current_roots=current_grant.value("roots").toObject();
        const auto published_roots=report.value("root_footprint").toObject();
        if(current_grant.value("generation").toString()!=scan_generation_)return false;
        for(auto it=published_roots.begin();it!=published_roots.end();++it){
            if(!current_roots.contains(it.key())||current_roots.value(it.key()).toString()!=quick_scan::root_identity(it.key())){
                return false;
            }
        }
#endif
        const auto visited=report.value("visited").toInteger(-1),elapsed=report.value("elapsed_ms").toInteger(-1);
        if(visited<0||visited>2000000||elapsed<0||elapsed>75000)return false;
        if(report.value("complete").toBool()){
            const auto roots=report.value("root_footprint").toObject();
            if(roots.size()!=scan_requested_roots_.size())return false;
            for(const auto& root:scan_requested_roots_)if(!roots.contains(root)||!roots.value(root).toObject().value("complete").toBool())return false;
        }
        return true;
}
void HomePage::finish(bool success){
    timeout_.stop();
    const auto tail=task_.readAllStandardOutput();
    if(output_.size()+tail.size()>256*1024)discarded_=true;else output_+=tail;
    const auto response_payload=std::exchange(output_,QByteArray{});
    request_.fill(0);request_.clear();
    update_deep_controls();
    const bool automatic_metadata=mode_=="scan"&&automatic_cycle_;
    // Schedule after the process-finished handler returns, including partial or
    // failed metadata passes. Deep analysis independently verifies each root.
    if(automatic_metadata)QTimer::singleShot(0,this,[this]{
        if(!automatic_cycle_||scans_paused_)return;
        // Home is a metadata dashboard. Full-file decoding is not needed.
        finish_automatic_cycle();
    });
    const bool live=mode_!="scan"||quick_scan_authority::live(scan_generation_,scan_run_);
    if(mode_=="scan")quick_scan_authority::release(scan_run_);
    if(discarded_){if(mode_=="scan"){clear_scan_results();render();}return;}
    if(!live){
        clear_scan_results();render();scan_status_->setText("Scan access revoked");return;
    }
    const auto report=QJsonDocument::fromJson(response_payload).object();
    if(!success||response_payload.size()>256*1024||report.isEmpty()){
        if(mode_=="scan"){clear_scan_results();render();scan_status_->setText("Quick Scan failed; no results published");}
        else scan_status_->setText("Storage refresh failed; displayed values may be stale");
        return;
    }
    if(mode_=="storage"){
        const auto list=report.value("devices").toArray();
        if(!report.value("devices").isArray()||list.size()>26){scan_status_->setText("Storage information unavailable");return;}
        QJsonArray checked;
        for(const auto& item:list){
            const auto d=item.toObject();const auto capacity=d.value("capacity").toInteger(-1),free=d.value("free").toInteger(-1);
            if(!QRegularExpression("^[A-Z]:/$").match(d.value("root").toString()).hasMatch()||capacity<=0||free<0||free>capacity){
                scan_status_->setText("Storage information unavailable");return;
            }
            checked.append(d);
        }
        const auto prior_devices=devices_;
        const auto prior_selection=selected_volume_;
        bool results_invalidated=false;
        devices_=checked;
        if(!deep_generation_.isEmpty()){
            QJsonObject before,after;
            for(const auto& value:prior_devices){const auto d=value.toObject();before.insert(d.value("root").toString(),d.value("volume_id"));}
            for(const auto& value:devices_){const auto d=value.toObject();after.insert(d.value("root").toString(),d.value("volume_id"));}
            if(before!=after){clear_deep(false);results_invalidated=true;}
        }
        if(!selected_volume_.isEmpty()){
            bool remains=false;
            for(const auto& item:devices_)if(item.toObject().value("root").toString()==selected_volume_)remains=true;
            if(!remains)selected_volume_.clear();
        }
        const auto previous=scan_result_.value("volumes").toObject();
        for(auto it=previous.begin();it!=previous.end();++it){
            bool same=false;
            for(const auto& item:devices_){const auto d=item.toObject();
                if(d.value("root").toString()==it.key()&&d.value("volume_id")==it.value().toObject().value("volume_id")){same=true;break;}}
            if(!same){clear_scan_results();results_invalidated=true;scan_status_->setText("Storage changed; automatic scan pending");break;}
        }
        if(prior_devices!=devices_||results_invalidated||prior_selection!=selected_volume_)render();
        if(scan_status_->text()=="Reading storage information..."||scan_status_->text().startsWith("Storage refresh failed")||
            scan_status_->text().startsWith("Storage request timed out")||scan_status_->text()=="Storage information unavailable")scan_status_->clear();
        const auto nav_signature=[](const QJsonArray& volumes){
            QJsonArray result;
            for(const auto& item:volumes){
                const auto volume=item.toObject();
                result.append(QJsonObject{{"root",volume.value("root")},{"label",volume.value("label")},{"volume_id",volume.value("volume_id")}});
            }
            return result;
        };
        const bool volume_changed=nav_signature(prior_devices)!=nav_signature(devices_);
        if((volume_changed||prior_selection!=selected_volume_)&&navigation_changed_)navigation_changed_();
        if(automatic_started_&&volume_changed&&!automatic_cycle_)queue_automatic_scan();
    }else{
        if(!validate_scan_report(report)){
            clear_scan_results();render();scan_status_->setText("Invalid scan result; no results published");return;
        }
        scan_result_=report;
#ifdef Q_OS_WIN
        for(const auto& root:approved_)if(quick_scan_authority::load().value("roots").toObject().value(root).toString()!=quick_scan::root_identity(root)){
            scan_result_["complete"]=false;break;
        }
#endif
        last_scan_time_=QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");
        const auto grant=quick_scan_authority::load();
        const auto scope=dashboard_history_qt::token(grant,devices_);
        if(!scope.isEmpty()&&scan_result_.value("complete").toBool())dashboard_history_qt::record(scope,scan_result_,grant,devices_);
        for(const auto& item:devices_){
            const auto drive=item.toObject().value("root").toString();
            const auto local_scope=dashboard_history_qt::token(grant,devices_,drive);
            if(!local_scope.isEmpty())dashboard_history_qt::record(local_scope,scan_result_,grant,devices_,drive);
        }
        render();
        scan_status_->setText(scan_result_.value("complete").toBool()?"Scan complete":"Partial scan");
        scan_status_->setToolTip(count_text(report.value("skipped").toInteger())+" excluded · "+count_text(report.value("errors").toInteger())+" unavailable");
    }
}
void HomePage::clear_scan_results(){
    scan_result_={};last_scan_time_.clear();
}
void HomePage::bind_actions(std::function<void()> library,std::function<void()> review,std::function<void()> access){
    open_library_=std::move(library);open_review_=std::move(review);open_access_=std::move(access);render();
}
void HomePage::set_review_summary(qint64 exact_groups,qint64 candidates,qint64 candidate_bytes){
    if(exact_groups_==exact_groups&&review_candidates_==candidates&&review_candidate_bytes_==candidate_bytes)return;
    exact_groups_=exact_groups;review_candidates_=candidates;review_candidate_bytes_=candidate_bytes;render();
}
void HomePage::select_volume(const QString& root){
    if(root==selected_volume_)return;
    if(!root.isEmpty()){
        bool found=false;
        for(const auto& item:devices_)if(item.toObject().value("root").toString()==root)found=true;
        if(!found)return;
    }
    selected_volume_=root;size_family_=0;render();
}
void HomePage::show_large_files(){
    QDialog dialog(this);dialog.setWindowTitle("Large media files");dialog.setMinimumWidth(460);
    auto* content_layout=new QVBoxLayout(&dialog);content_layout->setContentsMargins(18,16,18,14);content_layout->setSpacing(10);
    content_layout->addWidget(plain_label("Media files of at least 1 GiB","pageTitle"));
    const auto selected=selected_volume_.isEmpty()?scan_result_:scan_result_.value("volumes").toObject().value(selected_volume_).toObject();
    auto* total=plain_label(selected.isEmpty()?"Not scanned":count_text(selected.value("large_files").toInteger())+" files  |  "+bytes_text(selected.value("large_bytes").toInteger()),"storageValue");
    content_layout->addWidget(total);
    for(const auto& item:devices_){
        const auto volume=item.toObject();const auto root=volume.value("root").toString();
        if(!selected_volume_.isEmpty()&&selected_volume_!=root)continue;
        const auto observed=scan_result_.value("volumes").toObject().value(root).toObject();
        auto* line=new QHBoxLayout;line->addWidget(plain_label(drive_name(volume)),1);
        line->addWidget(plain_label(observed.isEmpty()?"Not scanned":count_text(observed.value("large_files").toInteger())+"  |  "+bytes_text(observed.value("large_bytes").toInteger())));
        content_layout->addLayout(line);
    }
    auto* note=plain_label(selected.value("complete").toBool()?"Approved folders only. Logical file size; no individual file paths retained.":
        "Approved folders only. Results may be incomplete; no individual file paths retained.","storageSubtle");
    note->setWordWrap(true);content_layout->addWidget(note);
    auto* close=new QPushButton("Close");content_layout->addWidget(close,0,Qt::AlignRight);
    connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);dialog.exec();
}
void HomePage::open_approved_directory(const QString& path){
#ifdef Q_OS_WIN
    const auto roots=quick_scan_authority::load().value("roots").toObject();
    if(path.isEmpty()||!open_directory_||!quick_scan::fixed_path(path)||quick_scan::root_identity(path).isEmpty())return;
    for(auto it=roots.begin();it!=roots.end();++it){
        if(quick_scan::contains_path(it.key(),path)&&quick_scan::root_identity(it.key())==it.value().toString()){
            open_directory_(path);return;
        }
    }
#else
    Q_UNUSED(path);
#endif
}
void HomePage::update_deep_controls(){
    cancel_->setVisible(!scans_paused_&&(automatic_cycle_||deep_state_->running||(busy()&&mode_=="scan")));
}
void HomePage::clear_deep(bool purge){
    ++deep_serial_;deep_->cancel();deep_generation_.clear();*deep_state_=dashboard_evidence_qt::State{};
    if(purge)dashboard_evidence_qt::purge();
}
void HomePage::start_deep(){
    if(scans_paused_||!automatic_cycle_){finish_automatic_cycle();return;}
    if(busy()||deep_->busy()){QTimer::singleShot(500,this,[this]{if(automatic_cycle_)start_deep();});return;}
    const auto grant=quick_scan_authority::load();
    if(!quick_scan_authority::content_analysis(grant)){finish_automatic_cycle();return;}
    const auto roots=grant.value("roots").toObject();
    QJsonObject selected;
#ifdef Q_OS_WIN
    QJsonObject available;
    for(auto it=roots.begin();it!=roots.end();++it)
        if(quick_scan::fixed_path(it.key())&&quick_scan::root_identity(it.key())==it.value().toString())available.insert(it.key(),it.value());
    for(auto it=available.begin();it!=available.end();++it){
        bool nested=false;for(auto other=available.begin();other!=available.end();++other)
            if(other.key().compare(it.key(),Qt::CaseInsensitive)!=0&&quick_scan::contains_path(other.key(),it.key())){nested=true;break;}
        if(!nested)selected.insert(it.key(),it.value());
    }
#endif
    if(selected.isEmpty()){scan_status_->setText("No verified approved folders");finish_automatic_cycle();return;}
    if(quick_scan_authority::load()!=grant){finish_automatic_cycle();return;}
    startup_scan_.stop();clear_deep(false);const auto serial=deep_serial_;
    deep_generation_=grant.value("generation").toString();deep_state_->running=true;deep_state_->stage="Starting";
    if(!deep_->start(this,deep_generation_,selected,QCoreApplication::applicationDirPath(),[this,serial](dashboard_evidence_qt::State state){
        if(serial!=deep_serial_||!quick_scan_authority::content_active(deep_generation_))return;
        *deep_state_=std::move(state);
        // Home contains metadata-only panels. Do not rebuild them for every
        // background content-analysis update.
        if(!deep_state_->running){finish_automatic_cycle();render();}
    })){clear_deep(false);scan_status_->setText("Analysis could not start");finish_automatic_cycle();}
    render();
}
void HomePage::render(){
    const auto* previous_directory=findChild<QComboBox*>("storageDirectorySelection");
    const auto folder_selection=previous_directory?previous_directory->currentData().toString():QString();
    clear_layout(devices_layout_);update_deep_controls();
    QJsonArray visible_volumes;
    qint64 capacity_sum=0,free_sum=0;
    QSet<QString> counted;
    for(const auto& item:devices_){
        const auto volume=item.toObject();
        if(!selected_volume_.isEmpty()&&volume.value("root").toString()!=selected_volume_)continue;
        visible_volumes.append(volume);
        const auto capacity=volume.value("capacity").toInteger(),free=volume.value("free").toInteger();
        const auto identity=volume.value("volume_id").toString();
        if(capacity<=0||free<0||free>capacity)continue;
        if((!identity.isEmpty()||!selected_volume_.isEmpty())&&!counted.contains(identity)&&
            capacity_sum<=std::numeric_limits<qint64>::max()-capacity&&free_sum<=std::numeric_limits<qint64>::max()-free){
            counted.insert(identity);capacity_sum+=capacity;free_sum+=free;
        }
    }
    const bool all=selected_volume_.isEmpty();
    heading_->setText(all?"All Storage":visible_volumes.isEmpty()?"Storage":drive_name(visible_volumes.first().toObject()));

    const auto observed=all?scan_result_:scan_result_.value("volumes").toObject().value(selected_volume_).toObject();
    const auto types=observed.value("types").toArray();
    const bool scanned=valid_types(types);
    const bool complete=scanned&&observed.value("complete").toBool();
    const QStringList category_names{"Images","Videos","Audio"};
    std::array<double,3> category_sizes{};
    qint64 file_count=0,logical_bytes=0;bool size_overflow=false;
    if(scanned)for(int i=0;i<3;++i){
        const auto entry=types[i].toObject();const auto size=entry.value("bytes").toInteger();
        category_sizes[static_cast<std::size_t>(i)]=static_cast<double>(size);
        file_count+=entry.value("files").toInteger();
        if(size>std::numeric_limits<qint64>::max()-logical_bytes)size_overflow=true;
        else if(!size_overflow)logical_bytes+=size;
    }
    const auto size_text=size_overflow?QString("Over limit"):bytes_text(logical_bytes);
    const double distribution_total=category_sizes[0]+category_sizes[1]+category_sizes[2];
    const auto used=capacity_sum-free_sum;
    QVBoxLayout* metric_layout{};
    auto* metrics=dashboard_card("storageMetrics",metric_layout);
    auto* metric_row=new QHBoxLayout;metric_row->setSpacing(10);
    const auto metric=[&](const QString& title,const QString& value,const QString& tooltip,DesktopGlyph symbol){
        auto* column=new QVBoxLayout;column->setSpacing(3);
        auto* line=new QHBoxLayout;line->setSpacing(5);
        auto* glyph=new QLabel;glyph->setPixmap(desktop_icon(symbol,QColor("#771719")).pixmap(17,17));line->addWidget(glyph);
        line->addWidget(plain_label(title,"storageMetricLabel"),1);column->addLayout(line);
        auto* number=plain_label(value,"storageValue");number->setProperty("metricName",title);number->setToolTip(tooltip);column->addWidget(number);
        metric_row->addLayout(column,1);
    };
    metric("Capacity",capacity_sum?bytes_text(capacity_sum):"—","Identified volumes",DesktopGlyph::Archive);
    metric("Used",capacity_sum?bytes_text(used):"—",capacity_sum?QString::number(100.0*static_cast<double>(used)/static_cast<double>(capacity_sum),'f',1)+"% used":QString(),DesktopGlyph::Files);
    metric("Free",capacity_sum?bytes_text(free_sum):"—",capacity_sum?QString::number(100.0*static_cast<double>(free_sum)/static_cast<double>(capacity_sum),'f',1)+"% free":QString(),DesktopGlyph::Archive);
    if(scanned){
        metric("Media files",count_text(file_count),complete?"Complete":"Partial",DesktopGlyph::Image);

    }else metric("Media files","—","Not indexed",DesktopGlyph::Image);
    metric("Scan state",scanned?(complete?"Complete":"Partial"):QString("Pending"),last_scan_time_,DesktopGlyph::Scan);
    metric_layout->addLayout(metric_row);devices_layout_->addWidget(metrics,0);
    auto* grid=new QGridLayout;grid->setObjectName("homeDashboardMosaic");grid->setContentsMargins(0,0,0,0);grid->setSpacing(6);

    const auto open_folder=[this](const QString& path){open_approved_directory(path);};
    const auto add=[&](QWidget* widget,int row,int column,int row_span,int column_span){widget->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);grid->addWidget(widget,row,column,row_span,column_span);};

    QVBoxLayout* volume_layout{};auto* volume_panel=dashboard_card("storageCapacityPanel",volume_layout);volume_panel->setProperty("dashboardPanel",1);
    section_heading(volume_layout,all?"Volume utilization":"Disk utilization",DesktopGlyph::Archive);
    if(!all){
        auto* utilization=new QHBoxLayout;utilization->setSpacing(7);
        auto* capacity_ring=new storage_charts::CapacityRing(capacity_sum,free_sum,capacity_sum?QString::number(100.*static_cast<double>(used)/static_cast<double>(capacity_sum),'f',1)+"%":QString("—"));
        capacity_ring->setMinimumSize(70,62);capacity_ring->setMaximumSize(100,100);utilization->addWidget(capacity_ring,1,Qt::AlignVCenter);
        auto* facts=new QVBoxLayout;facts->setSpacing(3);facts->addWidget(plain_label("Used   "+(capacity_sum?bytes_text(used):QString("—")),"storageLegendValue"));facts->addWidget(plain_label("Free   "+(capacity_sum?bytes_text(free_sum):QString("—")),"storageLegendValue"));utilization->addLayout(facts,2);volume_layout->addLayout(utilization,1);
    }else{
    auto* capacity_grid=new QGridLayout;capacity_grid->setContentsMargins(0,0,0,0);capacity_grid->setHorizontalSpacing(5);capacity_grid->setVerticalSpacing(1);
    capacity_grid->setColumnStretch(0,2);capacity_grid->setColumnStretch(1,3);
    const int volume_limit=qMin(5,static_cast<int>(visible_volumes.size()));
    int volume_row=0;
    for(int index=0;index<volume_limit;++index){
        const auto volume=visible_volumes[index].toObject();
        const auto cap=volume.value("capacity").toInteger(),available=volume.value("free").toInteger();
        if(cap<=0||available<0||available>cap)continue;
        auto* name=plain_label(drive_name(volume),"storageSubtle");name->setMinimumWidth(0);name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);name->setToolTip(name->text());
        auto* bar=new QProgressBar;bar->setObjectName("homeCapacityBar");bar->setRange(0,1000);bar->setTextVisible(false);bar->setFixedHeight(all?7:12);
        const double fraction=static_cast<double>(cap-available)/static_cast<double>(cap);
        bar->setValue(qRound(fraction*1000));bar->setToolTip(bytes_text(cap-available)+" used / "+bytes_text(cap));
        capacity_grid->addWidget(name,volume_row,0);capacity_grid->addWidget(bar,volume_row,1);
        capacity_grid->addWidget(plain_label(QString::number(100.*fraction,'f',1)+"%","storageLegendValue"),volume_row,2,Qt::AlignRight);++volume_row;
    }
    if(!volume_row)capacity_grid->addWidget(plain_label("Capacity unavailable","storageSubtle"),0,0,1,3);
    volume_layout->addLayout(capacity_grid,1);
    if(visible_volumes.size()>volume_limit)volume_layout->addWidget(plain_label(QString("%1 more volumes · select in sidebar").arg(visible_volumes.size()-volume_limit),"storageSubtle"));
    }
    add(volume_panel,0,0,1,4);
    QVBoxLayout* distribution_layout{};
    auto* distribution=dashboard_card("storagePanel",distribution_layout);
    distribution->setObjectName("storageComposition");distribution->setProperty("dashboardPanel",2);
    section_heading(distribution_layout,"Media composition",DesktopGlyph::Image);
    auto* dist_content=new QHBoxLayout;dist_content->setSpacing(8);
    auto* ring=new storage_charts::Distribution(category_sizes,scanned?size_text:"—",scanned?(complete?"Scanned":"Partial"):QString(),scanned);
    ring->setMinimumSize(78,64);ring->setMaximumSize(118,118);dist_content->addWidget(ring,1,Qt::AlignVCenter);
    ring->setToolTip(scanned?size_text+" · "+(complete?QString("Complete scope"):QString("Partial scope")):QString("Not indexed"));
    auto* legend=new QGridLayout;legend->setHorizontalSpacing(3);legend->setVerticalSpacing(2);
    for(int i=0;i<3;++i){
        auto* swatch=new QFrame;swatch->setFixedSize(8,8);swatch->setStyleSheet("background:"+storage_charts::media_category_colors[static_cast<std::size_t>(i)].name()+";border-radius:4px;");
        legend->addWidget(swatch,i,0);legend->addWidget(plain_label(category_names[i]),i,1);
        const auto value=scanned?bytes_text(types[i].toObject().value("bytes").toInteger()):QString("—");
        const auto percent=scanned&&distribution_total>0?QString::number(100.0*category_sizes[static_cast<std::size_t>(i)]/distribution_total,'f',1)+"%":QString("—");
        auto* family_bytes=plain_label(value,"storageLegendValue");family_bytes->setObjectName("storageFamilyBytes"+QString::number(i));legend->addWidget(family_bytes,i,2,Qt::AlignRight);
        legend->addWidget(plain_label(percent,"storageSubtle"),i,3,Qt::AlignRight);
        auto* family_count=plain_label(scanned?count_text(types[i].toObject().value("files").toInteger()):QString("—"),"storageSubtle");family_count->setObjectName("storageFamilyCount"+QString::number(i));legend->addWidget(family_count,i,4,Qt::AlignRight);
    }
    auto* legend_holder=new QWidget;legend_holder->setLayout(legend);legend_holder->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Maximum);
    dist_content->addWidget(legend_holder,2,Qt::AlignVCenter);distribution_layout->addLayout(dist_content,1);
    const bool ratio_known=scanned&&!size_overflow&&used>0;
    const auto ratio=ratio_known?QString::number(100.0*static_cast<double>(logical_bytes)/static_cast<double>(used),'f',1)+"%":QString("—");
    auto* density=plain_label(ratio,"storageLegendValue");density->setProperty("metricName","Media density");
    density->setToolTip("Logical media bytes / used disk bytes; approved scope, not allocated usage.");
    auto* density_row=new QHBoxLayout;density_row->setSpacing(4);density_row->addWidget(plain_label("Media density","storageSubtle"));density_row->addWidget(density);density_row->addStretch();
    density_row->addWidget(plain_label(ratio_known?QString::number(static_cast<double>(file_count)*1073741824./static_cast<double>(used),'f',2)+" files/GiB":QString("—"),"storageSubtle"));
    distribution_layout->addLayout(density_row);add(distribution,0,4,1,4);

    QVBoxLayout* format_layout{};auto* formats=dashboard_card("storageFileFormats",format_layout);formats->setProperty("dashboardPanel",3);
    section_heading(format_layout,"File format landscape",DesktopGlyph::Files);
    auto* treemap=new dashboard_charts_qt::FormatTreemap(observed);treemap->setMinimumHeight(65);format_layout->addWidget(treemap,1);add(formats,0,8,1,4);
        QVBoxLayout* size_layout{};
        auto* size_panel=dashboard_card("storagePanel",size_layout);size_panel->setObjectName("storageSizePanel");size_panel->setProperty("dashboardPanel",4);
        
        auto* size_header=new QHBoxLayout;size_header->addWidget(plain_label("File size distribution","storageSection"),1);
        auto* filter=new QComboBox;filter->setObjectName("storageSizeFilter");filter->addItems(QStringList{"All media","Images","Videos","Audio"});
        filter->setCurrentIndex(size_family_);filter->setToolTip("Filter size distribution by media type");
        size_header->addWidget(filter);
        auto* share=new QComboBox;share->setObjectName("storageSizeShare");share->addItems(QStringList{"By size","By count"});share->setCurrentIndex(size_by_count_?1:0);
        size_header->addWidget(share);size_layout->addLayout(size_header);
        connect(share,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int index){size_by_count_=index==1;QTimer::singleShot(0,this,[this]{render();});});
        auto* histogram=new QGridLayout;histogram->setContentsMargins(0,0,0,0);histogram->setHorizontalSpacing(4);histogram->setVerticalSpacing(1);
        histogram->setRowStretch(1,1);
        for(int i=0;i<6;++i)histogram->setColumnStretch(i,1);
        const QStringList bands{"<1 MiB","1–10 MiB","10–100 MiB","100 MiB–1 GiB","1–10 GiB","≥10 GiB"};
        std::array<qint64,quick_scan::size_band_count> counts{};
        std::array<quint64,quick_scan::size_band_count> sizes{};
        std::array<bool,quick_scan::size_band_count> size_overflows{};
        const bool has_distribution=scanned&&quick_scan::valid_size_distribution(observed);
        const auto families=observed.value("size_distribution").toArray();
        long double selected_total=0; qint64 selected_count=0;
        if(has_distribution)for(int family=0;family<3;++family){
            if(size_family_&&size_family_!=family+1)continue;
            const auto items=families[family].toArray();
            for(std::size_t band=0;band<quick_scan::size_band_count;++band){
                const auto entry=items[static_cast<qsizetype>(band)].toObject();
                const auto amount=static_cast<quint64>(entry.value("bytes").toInteger());
                counts[band]+=entry.value("files").toInteger();selected_count+=entry.value("files").toInteger();
                if(amount>std::numeric_limits<quint64>::max()-sizes[band])size_overflows[band]=true;
                else if(!size_overflows[band])sizes[band]+=amount;
                selected_total+=static_cast<long double>(amount);
            }
        }
        for(std::size_t band=0;band<quick_scan::size_band_count;++band){
            const int row=static_cast<int>(band)+1;
            const int column=static_cast<int>(band);
            auto* band_label=plain_label(bands[static_cast<qsizetype>(band)],"storageSubtle");band_label->setAlignment(Qt::AlignCenter);band_label->setToolTip(band_label->text());band_label->setMinimumWidth(0);band_label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);histogram->addWidget(band_label,3,column);
            auto* bar=new QProgressBar;bar->setObjectName("storageSizeBar");bar->setProperty("sizeBand",row);bar->setRange(0,1000);bar->setTextVisible(false);bar->setOrientation(Qt::Vertical);bar->setFixedWidth(30);bar->setMinimumHeight(28);bar->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Expanding);
            const auto denominator=size_by_count_?static_cast<long double>(selected_count):selected_total;
            const auto numerator=size_by_count_?static_cast<long double>(counts[band]):static_cast<long double>(sizes[band]);
            const bool known=has_distribution&&(size_by_count_||!size_overflows[band]);
            const auto fraction=known&&denominator>0?static_cast<double>(numerator/denominator):0.0;
            bar->setValue(qBound(0,qRound(1000.0*fraction),1000));
            bar->setToolTip(!has_distribution?"Not scanned":!known?"Over limit":QString::number(100.0*fraction,'f',1)+"%");
            histogram->addWidget(bar,1,column,Qt::AlignHCenter);
            auto* count_label=plain_label(has_distribution?count_text(counts[band]):QString("—"),"storageLegendValue");
            count_label->setObjectName("storageBandCount"+QString::number(row));count_label->setAlignment(Qt::AlignCenter);count_label->setMinimumWidth(0);count_label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);count_label->setToolTip(count_label->text()+" files");histogram->addWidget(count_label,0,column);
            const auto size_label=!has_distribution?QString("—"):(size_overflows[band]||sizes[band]>static_cast<quint64>(std::numeric_limits<qint64>::max()))?QString("Over limit"):bytes_text(static_cast<qint64>(sizes[band]));
            auto* amount_label=plain_label(size_label,"storageLegendValue");amount_label->setObjectName("storageBandBytes"+QString::number(row));
            amount_label->setAlignment(Qt::AlignCenter);amount_label->setMinimumWidth(0);amount_label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);amount_label->setToolTip(amount_label->text());histogram->addWidget(amount_label,2,column);
        }
        auto* histogram_holder=new QWidget;histogram_holder->setLayout(histogram);histogram_holder->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        size_layout->addWidget(histogram_holder,1);
        connect(filter,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int index){
            size_family_=qBound(0,index,3);QTimer::singleShot(0,this,[this]{render();});
        });
    add(size_panel,1,0,1,7);
    if(all){
        std::vector<DashboardRank> volume_rows;
        const auto records=scan_result_.value("volumes").toObject();
        for(const auto& item:visible_volumes){
            const auto volume=item.toObject();const auto root=volume.value("root").toString();const auto record=records.value(root).toObject();
            qint64 amount=-1,count=-1;const bool known=dashboard_totals(record,amount,count);
            volume_rows.push_back({drive_name(volume),root,known?amount:-1,known?count:-1,known&&record.value("complete").toBool()});
        }
        add(ranking_panel("Volume ranking","storageVolumeRanking",5,std::move(volume_rows),false,[this](const QString& root){QTimer::singleShot(0,this,[this,root]{select_volume(root);if(navigation_changed_)navigation_changed_();});}),1,7,1,5);
        std::vector<DashboardRank> root_rows;const auto records_by_root=observed.value("root_footprint").toObject();
        for(const auto& root:approved_){
            const auto record=records_by_root.value(root).toObject();qint64 amount=-1,count=-1;const bool known=dashboard_totals(record,amount,count);
            root_rows.push_back({QDir::toNativeSeparators(root),root,known?amount:-1,known?count:-1,known&&record.value("complete").toBool()});
        }
        add(ranking_panel("Approved folders coverage","storageApprovedCoverage",6,std::move(root_rows),true,open_folder),2,0,1,6);
    }else{
        auto* footprint=folder_footprint_card(observed,dashboard_evidence_qt::Summary{},open_folder,folder_selection);
        footprint->setProperty("dashboardPanel",5);add(footprint,1,7,1,5);
        add(hotspots_panel(observed,open_folder),2,6,1,6);
    }
    QVBoxLayout* timeline_layout{};auto* timeline=dashboard_card("storageMediaAge",timeline_layout);timeline->setProperty("dashboardPanel",all?7:6);
    section_heading(timeline_layout,"Media timeline",DesktopGlyph::Files);
    auto* heatmap=new dashboard_charts_qt::MediaAgeHeatmap(observed);heatmap->setMinimumSize(230,58);timeline_layout->addWidget(heatmap,1);
    add(timeline,2,all?6:0,1,6);

    QVBoxLayout* scan_layout{};auto* scan_panel=dashboard_card("storageScanIntelligencePanel",scan_layout);scan_panel->setProperty("dashboardPanel",8);
    section_heading(scan_layout,"Scan intelligence",DesktopGlyph::Scan);
    auto* scan_row=new QHBoxLayout;scan_row->setSpacing(12);
    const auto visited=observed.value("visited").toInteger(-1),elapsed=observed.value("elapsed_ms").toInteger(-1);
    const auto stat=[&](const QString& title,const QString& value,const QString& tip={}){
        auto* cell=new QVBoxLayout;cell->setSpacing(1);cell->addWidget(plain_label(title,"storageSubtle"));
        auto* label=plain_label(value,"dashboardCompactValue");label->setToolTip(tip);label->setMinimumWidth(0);label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);cell->addWidget(label);scan_row->addLayout(cell,1);
    };
    stat("Throughput",elapsed>0&&visited>=0?QString::number(1000.*static_cast<double>(visited)/static_cast<double>(elapsed),'f',0)+"/s":QString("—"));
    stat("Scanned entries",visited>=0?count_text(visited):QString("—"));
    int total_roots=0,finished_roots=0;
    const auto root_reports=observed.value("root_footprint").toObject();
    for(const auto& root:approved_)if(all||root.left(3).compare(selected_volume_,Qt::CaseInsensitive)==0){++total_roots;if(root_reports.value(root).toObject().value("complete").toBool())++finished_roots;}
    stat("Complete roots",total_roots?QString("%1 / %2").arg(finished_roots).arg(total_roots):QString("—"),"Approved roots with complete metadata scans; not a percentage of disk contents.");
    stat("Excluded / errors",scanned?count_text(observed.value("skipped").toInteger())+" / "+count_text(observed.value("errors").toInteger()):QString("—"));
    stat("Last update",last_scan_time_.isEmpty()?QString("—"):last_scan_time_);
    scan_layout->addLayout(scan_row,1);add(scan_panel,3,0,1,12);
    for(int i=0;i<12;++i)grid->setColumnStretch(i,1);
    grid->setRowStretch(0,4);grid->setRowStretch(1,4);grid->setRowStretch(2,4);grid->setRowStretch(3,2);
    devices_layout_->addLayout(grid,1);

}
bool HomePage::storage_dashboard_self_test(){
    HomePage page;
    for(int index=0;index<8;++index){
        const auto root=QString(QChar(static_cast<ushort>('C'+index)))+":/";
        page.devices_.append(QJsonObject{{"root",root},{"label","Fixture"},{"capacity",1000},{"free",250},
            {"volume_id",QString("fixture-%1").arg(index)},{"filesystem","NTFS"}});
    }
    page.render();
    if(page.heading_->text()!="All Storage"||!page.findChild<QWidget*>("storageDistributionChart")||
        !page.findChild<QWidget*>("storageSizePanel")||page.findChild<QWidget*>("homeDashboardNavigation")||
        page.findChild<QPushButton*>("storageNext")||page.findChild<QPushButton*>("storagePrevious")||
        page.findChildren<QProgressBar*>("homeCapacityBar").size()!=5)return false;
    page.select_volume("E:/");
    if(page.heading_->text()!="Fixture (E:)"||!page.findChild<QWidget*>("storageSizePanel")||
        !page.findChild<QWidget*>("storageCapacityChart")||!page.findChildren<QProgressBar*>("homeCapacityBar").isEmpty())return false;
    page.select_volume("X:/");if(page.selected_volume_!="E:/")return false;
    page.select_volume({});if(page.heading_->text()!="All Storage"||page.findChildren<QWidget*>("storageDistributionChart").size()!=1)return false;
    page.set_review_summary(2,3,1234);
    if(page.review_candidate_bytes_!=1234||page.findChild<QWidget*>("storageActivityChart"))return false;
    page.scan_result_=QJsonObject{{"complete",true},{"large_files",1},{"large_bytes",1073741824},
        {"types",QJsonArray{QJsonObject{{"files",2},{"bytes",100}},QJsonObject{{"files",1},{"bytes",1073741824}},QJsonObject{{"files",4},{"bytes",200}}}}};
    page.last_scan_time_="2026-01-01 12:00";
    page.render();
    auto* chart=page.findChild<QWidget*>("storageDistributionChart");
    if(!chart||!page.findChild<QWidget*>("storageScanIntelligencePanel")||page.findChild<QWidget*>("storageInsightsPanel"))return false;
    chart->resize(200,160);if(chart->grab().isNull())return false;
    QSet<int> panels;
    if(!page.findChildren<QTabWidget*>().isEmpty()||!page.findChildren<QScrollArea*>().isEmpty()||
        page.findChild<QPushButton*>("homeRefresh")||page.findChild<QPushButton*>("homeIntelligenceStart"))return false;
    for(const auto* widget:page.findChildren<QWidget*>()){
        const auto id=widget->property("dashboardPanel");if(id.isValid()){if(panels.contains(id.toInt()))return false;panels.insert(id.toInt());}
    }
    if(panels.size()!=8)return false;
    for(int i=1;i<=8;++i)if(!panels.contains(i))return false;
    const auto* mosaic=page.findChild<QGridLayout*>("homeDashboardMosaic");
    if(!mosaic||mosaic->count()!=8)return false;
    const std::array<std::array<int,4>,8> expected{{{0,0,1,4},{0,4,1,4},{0,8,1,4},{1,0,1,7},{1,7,1,5},{2,0,1,6},{2,6,1,6},{3,0,1,12}}};
    for(int index=0;index<mosaic->count();++index){
        const auto* panel_widget=mosaic->itemAt(index)->widget();if(!panel_widget)return false;
        const auto id=panel_widget->property("dashboardPanel").toInt();if(id<1||id>8)return false;
        std::array<int,4> actual{};mosaic->getItemPosition(index,&actual[0],&actual[1],&actual[2],&actual[3]);
        if(actual!=expected[static_cast<std::size_t>(id-1)])return false;
    }
    if(!page.findChild<QWidget*>("storageFormatTreemap")||!page.findChild<QWidget*>("storageAgeHeatmap")||
        !page.findChild<QWidget*>("storageVolumeRanking")||!page.findChild<QWidget*>("storageApprovedCoverage")||
        page.findChild<QWidget*>("storageHealthBoard")||page.findChild<QWidget*>("storageScanHealth")||
        page.findChild<QWidget*>("storageDirectoryFootprint")||page.findChild<QWidget*>("storageSpaceHotspots"))return false;
    page.select_volume("E:/");
    QSet<int> local_panels;
    for(const auto* widget:page.findChildren<QWidget*>()){
        const auto id=widget->property("dashboardPanel");if(id.isValid()){if(local_panels.contains(id.toInt()))return false;local_panels.insert(id.toInt());}
    }
    if(local_panels!=panels||!page.findChild<QWidget*>("storageDirectoryFootprint")||
        !page.findChild<QWidget*>("storageSpaceHotspots")||!page.findChild<QWidget*>("storageCapacityChart")||
        page.findChild<QWidget*>("storageVolumeRanking")||page.findChild<QWidget*>("storageApprovedCoverage"))return false;
    page.select_volume({});
    page.resize(1000,650);page.layout()->activate();page.show();QCoreApplication::processEvents();
    auto* content=page.findChild<QWidget*>("homeStorageContent");
    if(!content||content->geometry().bottom()>page.height()||page.height()>650)return false;
    quick_scan::Totals fixture;
    fixture.reference_time=storage_profile::day*10000;
    fixture.add("fixture.png",100,fixture.reference_time-storage_profile::day);
    fixture.add("fixture.mp4",quick_scan::gib,fixture.reference_time-30*storage_profile::day);
    fixture.add("fixture.flac",10*quick_scan::gib,0);
    page.scan_result_=fixture.json();auto volume_result=fixture.json();
    const QJsonObject fixture_root{{"types",volume_result.value("types")},{"complete",true}};
    const QJsonObject fixture_footprint{{"E:/Fixture",fixture_root}};
    page.scan_result_.insert("root_footprint",fixture_footprint);volume_result.insert("root_footprint",fixture_footprint);
    page.scan_result_.insert("volumes",QJsonObject{{"E:/",volume_result}});
    if(!quick_scan::valid_volume_distributions(page.scan_result_)||!storage_profile_qt::valid_volumes(page.scan_result_))return false;
    if(!storage_profile_qt::valid_footprints(page.scan_result_,QStringList{"E:/Fixture"})||storage_profile_qt::valid_footprints(page.scan_result_,QStringList{"E:/Other"}))return false;
    auto broken_profile=page.scan_result_;broken_profile["metadata_profile"]=QJsonObject{};
    if(storage_profile_qt::valid_volumes(broken_profile))return false;
    auto mismatched=page.scan_result_;mismatched["volumes"]=QJsonObject{};
    if(quick_scan::valid_volume_distributions(mismatched))return false;
    page.select_volume("E:/");
    auto* treemap=page.findChild<QWidget*>("storageFormatTreemap");auto* heatmap=page.findChild<QWidget*>("storageAgeHeatmap");
    if(!treemap||!heatmap||!treemap->accessibleDescription().contains(".PNG")||!heatmap->accessibleDescription().contains("Images <7d: 1 files"))return false;
    treemap->resize(320,120);heatmap->resize(420,120);
    if(treemap->grab().isNull()||heatmap->grab().isNull())return false;
    auto* combo=page.findChild<QComboBox*>("storageSizeFilter");
    if(!combo||(!page.findChild<QWidget*>("storageFileFormats")||!page.findChild<QWidget*>("storageMediaAge")||page.findChild<QWidget*>("storageMediaDetails"))||!page.findChild<QWidget*>("storageCapacityChart")||!page.findChild<QWidget*>("storageSpaceHotspots")||page.findChild<QWidget*>("storageAggregateSizes"))return false;
    combo->setCurrentIndex(2);QCoreApplication::processEvents();
    const auto* first_band=page.findChild<QLabel*>("storageBandCount1");
    const auto* fifth_band=page.findChild<QLabel*>("storageBandCount5");
    if(!first_band||!fifth_band||first_band->text()!=count_text(0)||fifth_band->text()!=count_text(1))return false;
    page.layout()->activate();QCoreApplication::processEvents();
    if(page.height()>650)return false;
    page.clear_scan_results();return page.scan_result_.isEmpty()&&page.last_scan_time_.isEmpty();
}

bool HomePage::volume_utilization_e2e(){
#ifdef Q_OS_WIN
    // Run the normal QProcess storage acquisition and Home rendering path,
    // without authorizing or scanning any user media.
    if(busy())return false;
    refresh();
    QEventLoop loop;QTimer poll,deadline;deadline.setSingleShot(true);
    connect(&poll,&QTimer::timeout,&loop,[this,&loop]{if(!busy())loop.quit();});
    connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
    poll.start(20);deadline.start(15000);if(busy())loop.exec();poll.stop();deadline.stop();
    if(busy()||devices_.isEmpty())return false;
    const auto metric=[this](const QString& name)->QString{
        for(const auto* label:findChildren<QLabel*>())if(label->property("metricName").toString()==name)return label->text();
        return {};
    };
    QSet<QString> identities;QJsonArray observations;
    qint64 total_capacity=0,total_free=0;
    for(const auto& item:devices_){
        const auto v=item.toObject();const auto drive=v.value("root").toString();
        const auto cap=v.value("capacity").toInteger(-1),free=v.value("free").toInteger(-1);
        const auto native=QDir::toNativeSeparators(drive).toStdWString();
        ULARGE_INTEGER available{},capacity{},actual_free{};
        if(!GetDiskFreeSpaceExW(native.c_str(),&available,&capacity,&actual_free)||cap<=0||free<0||free>cap||
            capacity.QuadPart!=static_cast<quint64>(cap)||actual_free.QuadPart>capacity.QuadPart)return false;
        const auto delta=std::abs(static_cast<long double>(free)-static_cast<long double>(actual_free.QuadPart));
        // The disk can change between the worker and independent observation.
        if(delta>std::max<long double>(64.0L*1024*1024,static_cast<long double>(cap)/100))return false;
        const auto id=v.value("volume_id").toString();
        if(!id.isEmpty()&&id!=quick_scan::volume_key(drive))return false;
        if(!id.isEmpty()&&!identities.contains(id)){
            if(cap>std::numeric_limits<qint64>::max()-total_capacity||free>std::numeric_limits<qint64>::max()-total_free)return false;
            identities.insert(id);total_capacity+=cap;total_free+=free;
        }
        select_volume(drive);QCoreApplication::processEvents();
        if(selected_volume_!=drive||metric("Capacity")!=bytes_text(cap)||metric("Used")!=bytes_text(cap-free)||metric("Free")!=bytes_text(free))return false;
        observations.append(QJsonObject{{"root",drive},{"capacity",cap},{"free_snapshot",free},{"free_oracle",static_cast<qint64>(actual_free.QuadPart)},
            {"volume_id_available",!id.isEmpty()},{"ui_capacity",metric("Capacity")},{"ui_used",metric("Used")},{"ui_free",metric("Free")}});
    }
    select_volume({});QCoreApplication::processEvents();
    if(!total_capacity||metric("Capacity")!=bytes_text(total_capacity)||metric("Used")!=bytes_text(total_capacity-total_free)||metric("Free")!=bytes_text(total_free))return false;
    const auto destination=qEnvironmentVariable("MEDIA_DASHBOARD_EVIDENCE_DIR");
    if(destination.isEmpty()||!QDir().mkpath(destination))return false;
    const QDir directory(destination);
    if(!grab().save(directory.filePath("01_volume_utilization.png")))return false;
    const auto report=QJsonDocument(QJsonObject{{"case","01_volume_utilization"},{"operation","normal storage refresh and volume selection"},
        {"volumes",observations},{"unique_identified_volumes",static_cast<qint64>(identities.size())},
        {"capacity",total_capacity},{"free",total_free},{"ui_capacity",metric("Capacity")},{"ui_used",metric("Used")},{"ui_free",metric("Free")}}).toJson(QJsonDocument::Indented);
    QSaveFile evidence(directory.filePath("01_volume_utilization.json"));
    return evidence.open(QIODevice::WriteOnly)&&evidence.write(report)==report.size()&&evidence.commit();
#else
    return false;
#endif
}

#ifdef MEDIA_DASHBOARD_QUALIFICATION
bool HomePage::metadata_dashboard_e2e(const QString& name){
#ifdef Q_OS_WIN
    const QStringList cases{"02_media_composition","03_file_size_distribution","04_file_format_treemap","05_directory_footprint","06_media_age_heatmap","21_media_density"};
    if(!cases.contains(name)||!quick_scan_authority::qualification_profile()||!quick_scan_authority::load().isEmpty()||busy())return false;
    const auto destination=qEnvironmentVariable("MEDIA_DASHBOARD_EVIDENCE_DIR");
    if(destination.isEmpty()||!QDir().mkpath(destination))return false;
    const QDir evidence_dir(destination);
    const auto fail=[&](const QString& reason){
        QSaveFile evidence(evidence_dir.filePath(name+".failure.txt"));
        if(evidence.open(QIODevice::WriteOnly)){
            const auto bytes=(reason+"\n"+scan_status_->text()+"\n").toUtf8();
            if(evidence.write(bytes)==bytes.size())evidence.commit();
        }
        return false;
    };
    const auto wait=[this](int milliseconds){
        QEventLoop loop;QTimer poll,deadline;deadline.setSingleShot(true);
        connect(&poll,&QTimer::timeout,&loop,[this,&loop]{if(!busy())loop.quit();});
        connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
        poll.start(20);deadline.start(milliseconds);if(busy())loop.exec();
        return !busy();
    };
    // Place generated sparse files in the private test output tree, not the
    // user's Downloads, AppData, system directories or any media library.
    QTemporaryDir fixture(evidence_dir.filePath("fixture-XXXXXX")),outside(evidence_dir.filePath("outside-XXXXXX"));
    if(!fixture.isValid()||!outside.isValid()||!QDir(fixture.path()).mkdir("nested"))return fail("Fixture workspace");
    const auto root=QDir::cleanPath(QDir::fromNativeSeparators(fixture.path()));
    if(quick_scan::root_identity(root).isEmpty())return fail("Fixture root is not eligible for normal consent");
    FILETIME now{};GetSystemTimeAsFileTime(&now);
    const auto reference=(static_cast<quint64>(now.dwHighDateTime)<<32)|now.dwLowDateTime;
    struct FixtureFile{QString path;quint64 size;int family;int band;int age;unsigned days;};
    constexpr quint64 MiB=1024ull*1024,GiB=1024ull*MiB;
    const QList<FixtureFile> inputs{
        {"first.PNG",11,0,0,0,1},{"nested/edge.jpg",MiB-1,0,0,1,14},
        {"nested/exact.jpg",MiB,0,1,2,45},{"ten.webp",10*MiB,0,2,3,200},
        {"hundred.png",100*MiB,0,3,4,500},{"big.png",GiB,0,4,5,1200},
        {"clip.mp4",17,1,0,0,1},{"nested/ten.webm",10*MiB-1,1,1,1,14},
        {"nested/hundred.mp4",100*MiB-1,1,2,2,45},{"huge.mp4",10*GiB,1,5,5,1200},
        {"song.flac",23,2,0,0,1},{"nested/one.wav",GiB-1,2,3,3,200},
        {"nested/ten.flac",10*GiB-1,2,4,4,500},{"zero.aac",0,2,0,0,1}
    };
    const auto make_file=[&](const QString& path,quint64 size,unsigned days){
        const auto native=QDir::toNativeSeparators(path).toStdWString();
        const quick_scan::Handle file(CreateFileW(native.c_str(),GENERIC_WRITE|FILE_WRITE_ATTRIBUTES,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(file.value==INVALID_HANDLE_VALUE)return false;
        if(size>=MiB){DWORD transferred{};if(!DeviceIoControl(file.value,FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&transferred,nullptr))return false;}
        LARGE_INTEGER extent{};extent.QuadPart=static_cast<LONGLONG>(size);
        if(!SetFilePointerEx(file.value,extent,nullptr,FILE_BEGIN)||!SetEndOfFile(file.value))return false;
        const auto timestamp=reference-static_cast<quint64>(days)*86400ull*10000000ull;
        FILETIME modified{static_cast<DWORD>(timestamp),static_cast<DWORD>(timestamp>>32)};
        return SetFileTime(file.value,nullptr,nullptr,&modified)!=FALSE;
    };
    std::array<std::array<quint64,6>,3> expected_files{},expected_bytes{};
    std::array<std::array<quint64,7>,3> age_files{},age_bytes{};
    QHash<QString,quint64> format_bytes,format_files;quint64 total_bytes=0;
    for(const auto& item:inputs){
        if(!make_file(fixture.filePath(item.path),item.size,item.days))return fail("Cannot create sparse metadata fixture");
        const auto family=static_cast<std::size_t>(item.family),band=static_cast<std::size_t>(item.band),age=static_cast<std::size_t>(item.age);
        ++expected_files[family][band];expected_bytes[family][band]+=item.size;
        ++age_files[family][age];age_bytes[family][age]+=item.size;
        const auto suffix="."+QFileInfo(item.path).suffix().toUpper();
        ++format_files[suffix];format_bytes[suffix]+=item.size;total_bytes+=item.size;
    }
    if(!make_file(fixture.filePath("ignored.txt"),73,1)||!make_file(fixture.filePath("hidden.png"),79,1)||
        !make_file(outside.filePath("outside.png"),83,1))return fail("Negative fixture");
    const auto hidden=QDir::toNativeSeparators(fixture.filePath("hidden.png")).toStdWString();
    if(!SetFileAttributesW(hidden.c_str(),FILE_ATTRIBUTE_HIDDEN))return fail("Hidden fixture");
    // Scope revocation and fixture cleanup happen even after a failed assertion.
    struct Cleanup{std::function<void()> fn;~Cleanup(){fn();}} cleanup{[this,&hidden]{revoke();SetFileAttributesW(hidden.c_str(),FILE_ATTRIBUTE_NORMAL);}};
    refresh();if(!wait(15000)||devices_.isEmpty())return fail("Real storage refresh failed");
    save_access({root},false);
    if(!approved_.contains(root)||quick_scan_authority::load().value("roots").toObject().size()!=1)return fail("Normal consent path failed");
    scan_authorized(false);
    if(!wait(75000)||scan_result_.isEmpty()||!scan_result_.value("complete").toBool())return fail("Real restricted scan incomplete");
    const auto report=scan_result_;
    if(!quick_scan::valid_volume_distributions(report)||!storage_profile_qt::valid_volumes(report)||
        !storage_profile_qt::valid_footprints(report,QStringList{root}))return fail("Published result validation");
    const auto families=report.value("size_distribution").toArray();
    for(std::size_t family=0;family<3;++family){
        const auto bands=families[static_cast<qsizetype>(family)].toArray();
        for(std::size_t band=0;band<6;++band){
            const auto row=bands[static_cast<qsizetype>(band)].toObject();
            if(row.value("files").toInteger()!=static_cast<qint64>(expected_files[family][band])||
                row.value("bytes").toInteger()!=static_cast<qint64>(expected_bytes[family][band]))return fail("Real size distribution oracle mismatch");
        }
    }
    const auto drive=root.left(3).toUpper();
    select_volume(drive);QCoreApplication::processEvents();
    if(selected_volume_!=drive||!findChild<QWidget*>("storageDistributionChart"))return fail("Real volume navigation");
    if(name=="02_media_composition"){
        for(std::size_t family=0;family<3;++family){
            quint64 count=0,amount=0;for(std::size_t band=0;band<6;++band){count+=expected_files[family][band];amount+=expected_bytes[family][band];}
            const auto* count_label=findChild<QLabel*>("storageFamilyCount"+QString::number(static_cast<int>(family)));
            const auto* bytes_label=findChild<QLabel*>("storageFamilyBytes"+QString::number(static_cast<int>(family)));
            if(!count_label||!bytes_label||count_label->text()!=count_text(static_cast<qint64>(count))||bytes_label->text()!=bytes_text(static_cast<qint64>(amount)))return fail("Composition display differs from oracle");
        }
    }else if(name=="03_file_size_distribution"){
        for(int filter=0;filter<=3;++filter){
            auto* selector=findChild<QComboBox*>("storageSizeFilter");if(!selector)return fail("Family selector");
            selector->setCurrentIndex(filter);QCoreApplication::processEvents();
            auto* share=findChild<QComboBox*>("storageSizeShare");if(!share)return fail("Share selector");
            share->setCurrentIndex(1);QCoreApplication::processEvents();
            quint64 count_total=0;
            for(std::size_t family=0;family<3;++family)if(!filter||filter==static_cast<int>(family)+1)
                for(auto count:expected_files[family])count_total+=count;
            for(int band=0;band<6;++band){
                quint64 count=0,amount=0;
                for(std::size_t family=0;family<3;++family)if(!filter||filter==static_cast<int>(family)+1){
                    count+=expected_files[family][static_cast<std::size_t>(band)];amount+=expected_bytes[family][static_cast<std::size_t>(band)];
                }
                const auto* n=findChild<QLabel*>("storageBandCount"+QString::number(band+1));
                const auto* b=findChild<QLabel*>("storageBandBytes"+QString::number(band+1));
                const auto* bar=[this,band]()->QProgressBar*{for(auto* x:findChildren<QProgressBar*>("storageSizeBar"))if(x->property("sizeBand").toInt()==band+1)return x;return nullptr;}();
                const auto expected=count_total?qRound(1000.0*static_cast<double>(count)/static_cast<double>(count_total)):0;
                if(!n||!b||!bar||n->text()!=count_text(static_cast<qint64>(count))||b->text()!=bytes_text(static_cast<qint64>(amount))||bar->value()!=expected)return fail("Rendered histogram oracle");
            }
        }
    }else if(name=="04_file_format_treemap"){
        auto* tree=dynamic_cast<dashboard_charts_qt::FormatTreemap*>(findChild<QWidget*>("storageFormatTreemap"));
        if(!tree||tree->grab().isNull()||tree->painted_area()<=0)return fail("Treemap paint");
        for(auto it=format_bytes.cbegin();it!=format_bytes.cend();++it){
            const auto fraction=tree->tile_area(it.key())/tree->painted_area();
            if(std::abs(fraction-static_cast<double>(it.value())/static_cast<double>(total_bytes))>1e-7||
                !tree->accessibleDescription().contains(it.key()+": "+dashboard_charts_qt::files_label(format_files.value(it.key()))+" files"))return fail("Treemap area or count oracle");
        }
    }else if(name=="05_directory_footprint"){
        directory_footprint::Tree tree;
        const auto record=report.value("root_footprint").toObject().value(root).toObject();
        if(!directory_footprint::parse(record,tree))return fail("Directory tree invalid");
        storage_profile::Count expected;for(const auto& input:inputs)if(input.path.startsWith("nested/"))expected.merge({1,input.size});
        bool found=false;
        for(const auto& node:tree.nodes)if(node.path=="nested"){
            storage_profile::Count actual;for(const auto& c:node.counts)if(!actual.merge(c))return fail("Directory count overflow");
            found=actual==expected;
        }
        if(!found)return fail("Nested directory oracle");
        auto* selection=findChild<QComboBox*>("storageDirectorySelection");
        if(!selection||!findChildren<QTabWidget*>().isEmpty())return fail("Directory controls");
        const auto index=selection->findData(root+"/nested");if(index<0)return fail("Nested navigation item");
        selection->setCurrentIndex(index);QCoreApplication::processEvents();
        const auto* value=findChild<QLabel*>("storageDirectoryTotals");
        if(!value||!value->text().contains(count_text(static_cast<qint64>(expected.files))+" files")||!value->text().contains(bytes_text(static_cast<qint64>(expected.bytes))))return fail("Directory UI oracle");
    }else if(name=="06_media_age_heatmap"){
        storage_profile_qt::Profile profile;if(!storage_profile_qt::parse(report,profile))return fail("Age profile");
        for(std::size_t i=0;i<3;++i)for(std::size_t j=0;j<7;++j){
            if(profile.ages[i][j].files!=age_files[i][j]||profile.ages[i][j].bytes!=age_bytes[i][j])return fail("Age oracle mismatch");
        }
        auto* heat=findChild<QWidget*>("storageAgeHeatmap");
        if(!heat||!findChildren<QTabWidget*>().isEmpty())return fail("Age panel");
        if(!heat->accessibleDescription().contains("Images <7d: 1 files")||heat->grab().isNull())return fail("Age heatmap render");
    }else if(name=="21_media_density"){
        qint64 used=-1;for(const auto& item:devices_){const auto v=item.toObject();if(v.value("root").toString()==drive)used=v.value("capacity").toInteger()-v.value("free").toInteger();}
        if(used<=0)return fail("Density denominator unavailable");
        const auto expected=QString::number(100.0*static_cast<double>(total_bytes)/static_cast<double>(used),'f',1)+"%";
        bool found=false;
        for(const auto* label:findChildren<QLabel*>())if(label->property("metricName").toString()=="Media density"&&label->text()==expected)found=true;
        if(!found)return fail("Density display oracle");
    }
    // Capture actual visible application state before revoking this fixture's consent.
    if(!grab().save(evidence_dir.filePath(name+".png")))return fail("Screenshot capture");
    const auto payload=QJsonDocument(QJsonObject{{"case",name},{"operation","normal consent, restricted quick scan, real volume selection"},
        {"expected_files",static_cast<qint64>(inputs.size())},{"expected_logical_bytes",static_cast<qint64>(total_bytes)},
        {"actual_report",report},{"scope_isolated",true}}).toJson(QJsonDocument::Indented);
    QSaveFile evidence(evidence_dir.filePath(name+".json"));
    return evidence.open(QIODevice::WriteOnly)&&evidence.write(payload)==payload.size()&&evidence.commit();
#else
    Q_UNUSED(name);return false;
#endif
}
#endif
