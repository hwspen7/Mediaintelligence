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
    content_layout=new QVBoxLayout(card);content_layout->setContentsMargins(9,7,9,7);content_layout->setSpacing(4);
    return card;
}
void section_heading(QVBoxLayout* content_layout,const QString& title,DesktopGlyph icon){
    auto* line=new QHBoxLayout;line->setSpacing(8);
    auto* glyph=new QLabel;glyph->setPixmap(desktop_icon(icon,QColor("#771719")).pixmap(17,17));
    line->addWidget(glyph);line->addWidget(plain_label(title,"storageSection"),1);content_layout->addLayout(line);
}
QFrame* metadata_profile_card(const QJsonObject& observed,bool age){
    QVBoxLayout* layout{};auto* card=dashboard_card("storagePanel",layout);
    card->setObjectName(age?"storageMediaAge":"storageFileFormats");card->setProperty("dashboardPanel",age?7:4);
    section_heading(layout,age?"Media age":"File extensions",DesktopGlyph::Files);
    if(age)layout->addWidget(new dashboard_charts_qt::MediaAgeHeatmap(observed),1);
    else layout->addWidget(new dashboard_charts_qt::FormatTreemap(observed),1);
    return card;
}
QFrame* history_card(const QJsonArray& points){
    QVBoxLayout* layout{};auto* card=dashboard_card("storagePanel",layout);card->setObjectName("storageHistory");card->setProperty("dashboardPanel",8);
    section_heading(layout,"Media history",DesktopGlyph::Files);
    layout->addWidget(new dashboard_history_qt::Trend(points),1);return card;
}
QFrame* folder_footprint_card(const QJsonObject& observed,const std::function<void(const QString&)>& open){
    QVBoxLayout* layout{};auto* card=dashboard_card("storagePanel",layout);card->setObjectName("storageDirectoryFootprint");card->setProperty("dashboardPanel",5);
    section_heading(layout,"Directory footprint",DesktopGlyph::Folder);
    const auto roots=observed.value("root_footprint").toObject();
    auto* folders=new QComboBox;folders->setObjectName("storageDirectorySelection");
    folders->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);folders->setMinimumContentsLength(9);folders->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    auto* detail=new QLabel;detail->setObjectName("storageDirectoryTotals");detail->setMinimumWidth(0);detail->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    auto* navigate=new QPushButton("Open");navigate->setObjectName("storageDirectoryOpen");navigate->setToolTip("Open selected directory in Library");
    auto* children=new QTableWidget(0,3);children->setObjectName("storageDirectoryChildren");
    children->setHorizontalHeaderLabels({"Directory","Files","Media size"});
    children->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
    children->horizontalHeader()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
    children->horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
    children->verticalHeader()->hide();children->setEditTriggers(QAbstractItemView::NoEditTriggers);
    children->setSelectionBehavior(QAbstractItemView::SelectRows);children->setSelectionMode(QAbstractItemView::SingleSelection);
    children->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);children->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);children->setMinimumHeight(48);children->verticalHeader()->setDefaultSectionSize(19);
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
            children->setItem(i,0,item);children->setItem(i,1,new QTableWidgetItem(count_text(child.value("files").toInteger())));
            children->setItem(i,2,new QTableWidgetItem(bytes_text(child.value("bytes").toInteger())));
        }
        if(names.size()>limit)detail->setText(detail->text()+" · Select other folders above");
        detail->setToolTip(detail->text());
    };
    QObject::connect(folders,qOverload<int>(&QComboBox::currentIndexChanged),card,[refresh](int){refresh();});
    QObject::connect(children,&QTableWidget::cellDoubleClicked,card,[=](int row,int){auto* item=children->item(row,0);if(item)folders->setCurrentIndex(folders->findData(item->data(Qt::UserRole)));});
    QObject::connect(navigate,&QPushButton::clicked,card,[=]{if(open)open(folders->currentData().toString());});
    refresh();return card;
}
QFrame* scan_health_card(bool complete,const QJsonObject& observed,const QString& last_scan,const dashboard_evidence_qt::State& state,const QString& drive){
    QVBoxLayout* layout{};auto* card=dashboard_card("storageScanHealth",layout);card->setProperty("dashboardPanel",9);
    section_heading(layout,"Scan intelligence",DesktopGlyph::Scan);
    const auto visited=observed.value("visited").toInteger(-1),elapsed=observed.value("elapsed_ms").toInteger(-1);
    const auto known=observed.contains("types");
    const bool analyzed=drive.isEmpty()?!state.scanned_drives.isEmpty():state.scanned_drives.contains(drive);
    const auto summary=drive.isEmpty()?state.overall:state.volumes.value(drive);
    const auto deep_count=[&](quint64 value){return analyzed?dashboard_evidence_qt::count_text(value):QString("—");};
    dashboard_panels_qt::stats(layout,{{"Coverage",known?(complete?"Complete":"Partial"):"Not indexed"},
        {"Entries",visited<0?QString("—"):count_text(visited)},
        {"Rate",elapsed>0&&visited>=0?QString::number(1000.0*static_cast<double>(visited)/static_cast<double>(elapsed),'f',0)+"/s":QString("—")},
        {"Excluded / errors",known?count_text(observed.value("skipped").toInteger())+" / "+count_text(observed.value("errors").toInteger()):QString("—")},
        {"Hashed / decoded",analyzed?deep_count(summary.hashed)+" / "+deep_count(summary.decoded):QString("—")},
        {"Reused / unavailable",analyzed?deep_count(summary.reused)+" / "+deep_count(summary.unavailable):QString("—")}},3);
    if(analyzed){
        auto* details=plain_label(QString("Index %1 · %2/%3 directories reused · %4/%5 pairs")
            .arg(state.index_published?"committed":"pending",deep_count(state.directories_reused),deep_count(state.directories_reused+state.directories_enumerated),
                deep_count(state.pairs_checked),deep_count(state.pairs_total)),"storageSubtle");
        details->setToolTip("All active analysis roots. Added "+deep_count(state.added)+", changed "+deep_count(state.changed)+", unchanged "+deep_count(state.unchanged)+", removed "+deep_count(state.removed)+
            ", hash reuse "+deep_count(state.hash_reused)+", filtered pairs "+deep_count(state.pairs_filtered)+", unavailable pairs "+deep_count(state.pairs_unavailable));
        details->setMinimumWidth(0);details->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);layout->addWidget(details);
    }
    auto* stamp=plain_label(last_scan.isEmpty()?QString("No scan snapshot"):last_scan,"storageSubtle");layout->addWidget(stamp);layout->addStretch();return card;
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
    auto* section_bar=new QWidget;section_bar->setObjectName("homeDashboardNavigation");auto* section_row=new QHBoxLayout(section_bar);
    section_row->setContentsMargins(0,0,0,0);section_row->setSpacing(5);
    sections_=new QButtonGroup(this);sections_->setExclusive(true);
    const QStringList names{"Overview","Storage","Media","Quality","Redundancy"};
    for(int i=0;i<names.size();++i){
        auto* button=new QPushButton(names[i]);button->setObjectName("homeDashboardSection"+QString::number(i));button->setProperty("dashboardSection",true);
        button->setCheckable(true);button->setMinimumHeight(27);sections_->addButton(button,i);section_row->addWidget(button);
    }
    sections_->button(0)->setChecked(true);section_row->addStretch(1);layout->addWidget(section_bar);
    connect(sections_,&QButtonGroup::idClicked,this,[this](int section){select_dashboard_section(section);});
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
    scan_result_={};last_scan_time_.clear();render();scan_status_->setText("Scanning...");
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
        if(quick_scan_authority::content_analysis(quick_scan_authority::load()))start_deep();
        else finish_automatic_cycle();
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
    selected_volume_=root;volume_page_=0;size_family_=0;render();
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
void HomePage::select_dashboard_section(int section){
    if(section<0||section>4)return;
    dashboard_section_=section;if(auto* button=sections_->button(section))button->setChecked(true);render();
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
        *deep_state_=std::move(state);scan_status_->setText(deep_state_->error.isEmpty()?deep_state_->stage:deep_state_->error);
        if(!deep_state_->running)finish_automatic_cycle();
        render();
    })){clear_deep(false);scan_status_->setText("Analysis could not start");finish_automatic_cycle();}
    render();
}
void HomePage::render(){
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
    const auto has_grant=[this](const QString& drive){
        for(const auto& root:approved_)if(root.left(3).compare(drive,Qt::CaseInsensitive)==0)return true;
        return false;
    };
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
    metric_layout->addLayout(metric_row);devices_layout_->addWidget(metrics,0);
    auto* grid=new QGridLayout;grid->setContentsMargins(0,0,0,0);grid->setSpacing(6);
    auto add=[&](QWidget* widget,int row,int column,int span=1){
        widget->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        grid->addWidget(widget,row,column,1,span);
    };
    const auto& deep=*deep_state_;
    const auto summary=all?deep.overall:deep.volumes.value(selected_volume_);
    const bool analyzed=all?!deep.scanned_drives.isEmpty():deep.scanned_drives.contains(selected_volume_);
    if(dashboard_section_>=2){
        auto* scope=plain_label(!analyzed?(deep.running?QString("Analyzing media"):quick_scan_authority::content_analysis(quick_scan_authority::load())?QString("Awaiting automatic content analysis"):QString("Content analysis requires Privacy access")):QString("Analyzed scope: ")+deep.scanned_drives.join(", ")+(deep.running?" · In progress":deep.inventory_complete?" · Observed scope complete":" · Partial"),"storageSubtle");
        scope->setMinimumWidth(0);scope->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);devices_layout_->addWidget(scope,0);
    }
    const auto open_folder=[this](const QString& path){open_approved_directory(path);};
    if(dashboard_section_==0){
        if(all){
    QVBoxLayout* volume_layout{};
    auto* volume_panel=dashboard_card("storageCapacityPanel",volume_layout);volume_panel->setProperty("dashboardPanel",1);
    auto* volume_header=new QHBoxLayout;
    volume_header->addWidget(plain_label("Volume utilization","storageSection"),1);
    const int volume_count=static_cast<int>(visible_volumes.size());
    const int page_count=qMax(1,(volume_count+volumes_per_page-1)/volumes_per_page);
    volume_page_=qBound(0,volume_page_,page_count-1);
    if(page_count>1){
        auto* previous=new QPushButton("‹");previous->setObjectName("storagePrevious");previous->setAccessibleName("Previous volumes");
        auto* next=new QPushButton("›");next->setObjectName("storageNext");next->setAccessibleName("Next volumes");
        previous->setFixedSize(26,24);next->setFixedSize(26,24);
        previous->setEnabled(volume_page_>0);next->setEnabled(volume_page_+1<page_count);
        const auto navigate=[this](int direction){QTimer::singleShot(0,this,[this,direction]{volume_page_+=direction;render();});};
        connect(previous,&QPushButton::clicked,this,[navigate]{navigate(-1);});
        connect(next,&QPushButton::clicked,this,[navigate]{navigate(1);});
        volume_header->addWidget(previous);volume_header->addWidget(plain_label(QString::number(volume_page_+1)+" / "+QString::number(page_count),"storageSubtle"));volume_header->addWidget(next);
    }
    volume_layout->addLayout(volume_header);
    auto* table=new QGridLayout;table->setHorizontalSpacing(10);table->setVerticalSpacing(4);
    table->setColumnStretch(0,3);table->setColumnStretch(2,4);table->setColumnStretch(3,2);table->setColumnStretch(4,2);
    const QStringList columns{"Volume","Format","Usage","Used","Free","Media"};
    for(int column=0;column<columns.size();++column)table->addWidget(plain_label(columns[column],"storageSubtle"),0,column);
    const int first=volume_page_*volumes_per_page,last=qMin(volume_count,first+volumes_per_page);
    for(int index=first;index<last;++index){
        const auto volume=visible_volumes[index].toObject();const auto root=volume.value("root").toString();
        const auto capacity=volume.value("capacity").toInteger(),free=volume.value("free").toInteger();
        if(capacity<=0||free<0||free>capacity)continue;
        const int row=index-first+1;
        auto* name=plain_label(drive_name(volume),"storageVolumeName");name->setToolTip(name->text());name->setMinimumWidth(0);name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);table->addWidget(name,row,0);
        table->addWidget(plain_label(volume.value("filesystem").toString(),"storageSubtle"),row,1);
        auto* progress=new QProgressBar;progress->setObjectName("homeCapacityBar");progress->setRange(0,1000);
        progress->setValue(qRound(1000.0*static_cast<double>(capacity-free)/static_cast<double>(capacity)));progress->setTextVisible(false);progress->setFixedHeight(7);
        progress->setToolTip(QString::number(100.0*static_cast<double>(capacity-free)/static_cast<double>(capacity),'f',1)+"% used");table->addWidget(progress,row,2);
        table->addWidget(plain_label(bytes_text(capacity-free)),row,3);
        table->addWidget(plain_label(bytes_text(free)),row,4);
        const auto result=scan_result_.value("volumes").toObject().value(root).toObject();
        const bool known=valid_types(result.value("types").toArray());
        qint64 media_bytes=0;bool overflow=false;
        if(known)for(const auto& entry:result.value("types").toArray()){
            const auto amount=entry.toObject().value("bytes").toInteger();
            if(amount>std::numeric_limits<qint64>::max()-media_bytes)overflow=true;else media_bytes+=amount;
        }
        auto* status=plain_label(!known?(has_grant(root)?QString("Pending"):QString("No access")):overflow?"Over limit":bytes_text(media_bytes)+(result.value("complete").toBool()?"":" *"),"storageScanState");
        status->setToolTip(!known?"Not scanned":result.value("complete").toBool()?"Approved folders scanned":"Partial scan of approved folders");
        status->setProperty("scanned",known);table->addWidget(status,row,5);
    }
    if(visible_volumes.isEmpty())table->addWidget(plain_label("No accessible volumes","storageSubtle"),1,0,1,6);
    volume_layout->addLayout(table,1);
            add(volume_panel,0,0);
        }else{
            QVBoxLayout* usage_layout{};auto* usage_panel=dashboard_card("storageCapacityPanel",usage_layout);usage_panel->setProperty("dashboardPanel",1);
            section_heading(usage_layout,"Volume utilization",DesktopGlyph::Archive);
            auto* line=new QHBoxLayout;line->setSpacing(10);
            auto* capacity_ring=new storage_charts::CapacityRing(capacity_sum,free_sum,capacity_sum?QString("Usage"):QString("—"));
            capacity_ring->setMaximumSize(145,145);line->addWidget(capacity_ring,1,Qt::AlignVCenter);
            auto* facts=new QVBoxLayout;facts->setSpacing(4);
            if(!visible_volumes.isEmpty()){
                facts->addWidget(plain_label(visible_volumes.first().toObject().value("filesystem").toString(),"storageLegendValue"));
            }
            facts->addWidget(plain_label("Used  "+(capacity_sum?bytes_text(used):QString("—")),"storageLegendValue"));
            facts->addWidget(plain_label("Free  "+(capacity_sum?bytes_text(free_sum):QString("—")),"storageLegendValue"));
            line->addLayout(facts,1);usage_layout->addLayout(line,1);add(usage_panel,0,0);
        }
    QVBoxLayout* distribution_layout{};
    auto* distribution=dashboard_card("storagePanel",distribution_layout);
    distribution->setObjectName("storageComposition");distribution->setProperty("dashboardPanel",2);
    section_heading(distribution_layout,"Media composition",DesktopGlyph::Image);
    auto* dist_content=new QHBoxLayout;dist_content->setSpacing(8);
    auto* ring=new storage_charts::Distribution(category_sizes,scanned?size_text:"—",scanned?(complete?"Scanned":"Partial"):QString(),scanned);
    ring->setMaximumSize(145,145);dist_content->addWidget(ring,1,Qt::AlignVCenter);
    auto* legend=new QGridLayout;legend->setHorizontalSpacing(8);legend->setVerticalSpacing(5);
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
        add(distribution,0,1);
        QVBoxLayout* density_layout{};auto* density=dashboard_card("storageDensity",density_layout);density->setProperty("dashboardPanel",6);
        section_heading(density_layout,"Media density",DesktopGlyph::Files);
        const bool ratio_known=scanned&&!size_overflow&&used>0;
        const auto ratio=ratio_known?QString::number(100.0*static_cast<double>(logical_bytes)/static_cast<double>(used),'f',1)+"%":QString("—");
        auto* density_number=plain_label(ratio,"storageValue");density_number->setProperty("metricName","Media density");density_layout->addWidget(density_number);
        auto* density_bar=new QProgressBar;density_bar->setRange(0,1000);density_bar->setTextVisible(false);density_bar->setFixedHeight(9);
        density_bar->setValue(ratio_known?qBound(0,qRound(1000.0*qMin(1.,static_cast<double>(logical_bytes)/static_cast<double>(used))),1000):0);
        density_layout->addWidget(density_bar);
        dashboard_panels_qt::stats(density_layout,{{"Logical media",scanned?size_text:QString("—")},{"Files / GiB used",ratio_known?QString::number(static_cast<double>(file_count)*1073741824./static_cast<double>(used),'f',2):QString("—")}});
        density->setToolTip("Logical media size divided by used disk capacity; approved scope, not physical allocated usage.");
        density_layout->addStretch();add(density,1,0);
        add(scan_health_card(complete,observed,last_scan_time_,deep,selected_volume_),1,1);
    }else if(dashboard_section_==1){
        QVBoxLayout* size_layout{};
        auto* size_panel=dashboard_card("storagePanel",size_layout);size_panel->setObjectName("storageSizePanel");size_panel->setProperty("dashboardPanel",3);
        
        auto* size_header=new QHBoxLayout;size_header->addWidget(plain_label("File size distribution","storageSection"),1);
        auto* filter=new QComboBox;filter->setObjectName("storageSizeFilter");filter->addItems(QStringList{"All media","Images","Videos","Audio"});
        filter->setCurrentIndex(size_family_);filter->setToolTip("Filter size distribution by media type");
        size_header->addWidget(filter);
        auto* share=new QComboBox;share->setObjectName("storageSizeShare");share->addItems(QStringList{"By size","By count"});share->setCurrentIndex(size_by_count_?1:0);
        size_header->addWidget(share);size_layout->addLayout(size_header);
        connect(share,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int index){size_by_count_=index==1;QTimer::singleShot(0,this,[this]{render();});});
        auto* histogram=new QGridLayout;histogram->setHorizontalSpacing(8);histogram->setVerticalSpacing(3);
        histogram->setColumnStretch(1,1);
        histogram->addWidget(plain_label("Size","storageSubtle"),0,0);
        histogram->addWidget(plain_label("Media share","storageSubtle"),0,1);
        histogram->addWidget(plain_label("Files","storageSubtle"),0,2,Qt::AlignRight);
        histogram->addWidget(plain_label("Size","storageSubtle"),0,3,Qt::AlignRight);
        const QStringList bands{"< 1 MiB","1–10 MiB","10–100 MiB","100 MiB–1 GiB","1–10 GiB","≥ 10 GiB"};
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
            histogram->addWidget(plain_label(bands[static_cast<qsizetype>(band)]),row,0);
            auto* bar=new QProgressBar;bar->setObjectName("storageSizeBar");bar->setProperty("sizeBand",row);bar->setRange(0,1000);bar->setTextVisible(false);bar->setFixedHeight(7);
            const auto denominator=size_by_count_?static_cast<long double>(selected_count):selected_total;
            const auto numerator=size_by_count_?static_cast<long double>(counts[band]):static_cast<long double>(sizes[band]);
            const bool known=has_distribution&&(size_by_count_||!size_overflows[band]);
            const auto fraction=known&&denominator>0?static_cast<double>(numerator/denominator):0.0;
            bar->setValue(qBound(0,qRound(1000.0*fraction),1000));
            bar->setToolTip(!has_distribution?"Not scanned":!known?"Over limit":QString::number(100.0*fraction,'f',1)+"%");
            histogram->addWidget(bar,row,1);
            auto* count_label=plain_label(has_distribution?count_text(counts[band]):QString("—"),"storageLegendValue");
            count_label->setObjectName("storageBandCount"+QString::number(row));histogram->addWidget(count_label,row,2,Qt::AlignRight);
            const auto size_label=!has_distribution?QString("—"):(size_overflows[band]||sizes[band]>static_cast<quint64>(std::numeric_limits<qint64>::max()))?QString("Over limit"):bytes_text(static_cast<qint64>(sizes[band]));
            auto* amount_label=plain_label(size_label,"storageLegendValue");amount_label->setObjectName("storageBandBytes"+QString::number(row));
            histogram->addWidget(amount_label,row,3,Qt::AlignRight);
        }
        auto* histogram_holder=new QWidget;histogram_holder->setLayout(histogram);histogram_holder->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Maximum);
        size_layout->addWidget(histogram_holder,1);
        connect(filter,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int index){
            size_family_=qBound(0,index,3);QTimer::singleShot(0,this,[this]{render();});
        });
        add(size_panel,0,0,3);add(metadata_profile_card(observed,false),0,3,3);
        add(analyzed&&!summary.folders.isEmpty()?dashboard_evidence_qt::directory_panel(summary,open_folder):folder_footprint_card(observed,open_folder),1,0,2);
        add(metadata_profile_card(observed,true),1,2,2);
        add(history_card(dashboard_history_qt::load(dashboard_history_qt::token(quick_scan_authority::load(),devices_,selected_volume_))),1,4,2);
        for(int i=0;i<6;++i)grid->setColumnStretch(i,1);
    }else if(dashboard_section_==2){
        using dashboard_panels_qt::Shape;
        add(dashboard_panels_qt::distributions(10,"Resolution profile",summary,analyzed,{{"Image / video resolution","Resolution",Shape::columns}}),0,0);
        add(dashboard_panels_qt::distributions(11,"Codec distribution",summary,analyzed,{{"Source codecs","Source codec",Shape::bars}}),0,1);
        add(dashboard_panels_qt::distributions(12,"Duration distribution",summary,analyzed,{{"Video estimate","Duration estimate",Shape::columns},{"Decoded audio","Decoded audio duration",Shape::columns}},2),1,0);
        add(dashboard_panels_qt::distributions(13,"Audio profile",summary,analyzed,{{"Sample rate","Audio rate"},{"Channels","Audio channels"},{"Source bit depth","Source depth"}},3),1,1);
    }else if(dashboard_section_==3){
        using dashboard_panels_qt::Shape;
        add(dashboard_panels_qt::distributions(14,"Media quality profile",summary,analyzed,{{"Calibrated quality","Calibrated quality",Shape::segments},{"Clipping","Quality"},{"Blur","Blur evidence"},{"Noise","Noise evidence"}},2),0,0);
        add(dashboard_panels_qt::distributions(15,"HDR profile",summary,analyzed,{{"Transfer","HDR transfer",Shape::segments},{"HDR metadata","HDR side data"}},2),0,1);
        add(dashboard_panels_qt::distributions(16,"File integrity & metadata coverage",summary,analyzed,{{"Decode integrity","Integrity"},{"Container","Container integrity"},{"Stream integrity","Stream integrity"},{"Media tags","Metadata"},{"Stream tags","Stream metadata"}},5),1,0,2);
    }else{
        add(dashboard_panels_qt::redundancy(summary,analyzed),0,0);
        add(dashboard_panels_qt::recovery(summary,analyzed),0,1);
        QVBoxLayout* coverage_layout{};auto* coverage=dashboard_card("dashboardAnalysisCoverage",coverage_layout);
        // A single scope/status strip, not an additional analytic panel.
        const auto state_text=!analyzed?QString("Not analyzed"):deep.stage;
        auto* coverage_label=plain_label(state_text,"storageSubtle");coverage_layout->addWidget(coverage_label);
        coverage->setToolTip("Analysis scope: "+deep.scanned_drives.join(", ")+"; pair comparisons "+dashboard_evidence_qt::count_text(deep.pairs_checked)+" / "+dashboard_evidence_qt::count_text(deep.pairs_total));
        grid->addWidget(coverage,1,0,1,2);
    }
    if(dashboard_section_!=1){grid->setColumnStretch(0,1);grid->setColumnStretch(1,1);}
    grid->setRowStretch(0,dashboard_section_==1?5:1);grid->setRowStretch(1,dashboard_section_==4?0:dashboard_section_==1?4:1);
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
        page.findChild<QScrollArea*>("homeStorageScroll")||page.findChild<QWidget*>("storageActivityChart")||
        (page.findChild<QPushButton*>("homePrivacy")||page.findChild<QPushButton*>("homeQuickScan"))||page.findChild<QWidget*>("storageInsightsPanel")||page.findChild<QWidget*>("storageActionsPanel")||page.findChild<QWidget*>("storageAggregateSizes")||page.findChild<QWidget*>("storageSizePanel")||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=5)return false;
    auto* next=page.findChild<QPushButton*>("storageNext");
    if(!next||!next->isEnabled())return false;
    next->click();QCoreApplication::processEvents();
    if(page.volume_page_!=1||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=3)return false;
    page.select_volume("E:/");
    if(page.heading_->text()!="Fixture (E:)"||page.findChild<QWidget*>("storageSizePanel")||!page.findChild<QWidget*>("storageCapacityChart")||(page.findChild<QPushButton*>("homePrivacy")||page.findChild<QPushButton*>("homeQuickScan"))||!page.findChildren<QProgressBar*>("homeCapacityBar").isEmpty())return false;
    page.select_volume("X:/");if(page.selected_volume_!="E:/")return false;
    page.select_volume({});if(page.heading_->text()!="All Storage"||page.volume_page_!=0||
        page.findChildren<QWidget*>("storageDistributionChart").size()!=1)return false;
    page.set_review_summary(2,3,1234);
    if(page.review_candidate_bytes_!=1234||page.findChild<QWidget*>("storageActivityChart"))return false;
    page.scan_result_=QJsonObject{{"complete",true},{"large_files",1},{"large_bytes",1073741824},
        {"types",QJsonArray{QJsonObject{{"files",2},{"bytes",100}},QJsonObject{{"files",1},{"bytes",1073741824}},QJsonObject{{"files",4},{"bytes",200}}}}};
    page.last_scan_time_="2026-01-01 12:00";
    page.render();
    auto* chart=page.findChild<QWidget*>("storageDistributionChart");
    if(!chart||!page.findChild<QWidget*>("storageScanHealth")||page.findChild<QWidget*>("storageInsightsPanel"))return false;
    chart->resize(200,160);if(chart->grab().isNull())return false;
    QSet<int> panels;
    for(int section=0;section<5;++section){
        page.select_dashboard_section(section);QCoreApplication::processEvents();
        if(!page.findChildren<QTabWidget*>().isEmpty()||!page.findChildren<QScrollArea*>().isEmpty()||page.findChild<QPushButton*>("homeRefresh")||page.findChild<QPushButton*>("homeIntelligenceStart"))return false;
        for(const auto* widget:page.findChildren<QWidget*>()){
            const auto id=widget->property("dashboardPanel");if(id.isValid()){if(panels.contains(id.toInt()))return false;panels.insert(id.toInt());}
        }
    }
    if(panels.size()!=18)return false;
    for(int i=1;i<=18;++i)if(!panels.contains(i))return false;
    page.select_dashboard_section(1);
    if(!page.findChild<QWidget*>("storageFormatTreemap")||!page.findChild<QWidget*>("storageAgeHeatmap")||!page.findChild<QWidget*>("storageDirectoryFootprint")||!page.findChild<QWidget*>("storageHistory"))return false;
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
    if(!combo||(!page.findChild<QWidget*>("storageFileFormats")||!page.findChild<QWidget*>("storageMediaAge")||page.findChild<QWidget*>("storageMediaDetails"))||page.findChild<QWidget*>("storageCapacityChart")||page.findChild<QWidget*>("storageAggregateSizes"))return false;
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
    if(name=="03_file_size_distribution"||name=="04_file_format_treemap"||name=="05_directory_footprint"||name=="06_media_age_heatmap")select_dashboard_section(1);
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
