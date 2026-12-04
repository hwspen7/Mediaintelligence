#include "home.hpp"
#include "../components/icons.hpp"
#include "../components/storage_charts.hpp"
#include "../services/quick_scan.hpp"
#include <QMouseEvent>
#include <array>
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
        automatic_choice=new QCheckBox("Scan approved folders when MediaIntelligence opens",this);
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
    card->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    content_layout=new QVBoxLayout(card);content_layout->setContentsMargins(10,7,10,7);content_layout->setSpacing(5);
    return card;
}
void section_heading(QVBoxLayout* content_layout,const QString& title,DesktopGlyph icon){
    auto* line=new QHBoxLayout;line->setSpacing(8);
    auto* glyph=new QLabel;glyph->setPixmap(desktop_icon(icon,QColor("#771719")).pixmap(17,17));
    line->addWidget(glyph);line->addWidget(plain_label(title,"storageSection"),1);content_layout->addLayout(line);
}
QFrame* scan_health_card(bool complete,const QJsonObject& observed,const QString& last_scan){
    QVBoxLayout* layout{};
    auto* card=dashboard_card("storagePanel",layout);card->setObjectName("storageScanHealth");
    section_heading(layout,"Scan status",DesktopGlyph::Scan);
    auto* summary=new QHBoxLayout;summary->setSpacing(24);
    const auto add=[&](const QString& title,const QString& value){
        auto* column=new QVBoxLayout;
        column->addWidget(plain_label(title,"storageMetricLabel"));
        column->addWidget(plain_label(value,"storageLegendValue"));
        summary->addLayout(column,1);
    };
    add("Coverage",complete?"Complete":"Partial");
    add("Excluded",count_text(observed.value("skipped").toInteger()));
    add("Errors",count_text(observed.value("errors").toInteger()));
    add("Scanned",last_scan);
    layout->addLayout(summary);
    return card;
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
HomePage::HomePage(QWidget* parent):QWidget(parent){
    setObjectName("homePage");
    const auto saved=quick_scan_authority::load().value("roots").toObject();
    for(const auto& path:saved.keys())
        if(!approved_.contains(path,Qt::CaseInsensitive))approved_<<path;
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(14,10,14,8);layout->setSpacing(7);
    auto* top=new QHBoxLayout;
    heading_=plain_label("All Storage","pageTitle");top->addWidget(heading_);top->addStretch();
    scan_status_=plain_label(QString(),"homeScanStatus");scan_status_->setMaximumWidth(190);top->addWidget(scan_status_);
    refresh_=new QPushButton("Refresh");refresh_->setObjectName("homeRefresh");
    refresh_->setToolTip("Refresh disk capacity and automatically authorized media statistics");
    cancel_=new QPushButton("Cancel");cancel_->setObjectName("homeCancelScan");cancel_->hide();
    top->addWidget(refresh_);top->addWidget(cancel_);layout->addLayout(top);
    auto* content=new QWidget;content->setObjectName("homeStorageContent");
    devices_layout_=new QVBoxLayout(content);devices_layout_->setContentsMargins(0,0,0,0);devices_layout_->setSpacing(7);
    layout->addWidget(content,1);
    connect(refresh_,&QPushButton::clicked,this,[this]{if(!busy()){refresh();queue_automatic_scan();}});
    connect(cancel_,&QPushButton::clicked,this,[this]{
        startup_scan_.stop();
        if(stop_scan())scan_status_->setText("Quick Scan cancelled");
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
        if(!quick_scan_authority::automatic(quick_scan_authority::load()))return;
        if(busy()){
            if(mode_=="storage")startup_scan_.start(250);
            return;
        }
        scan_authorized(true);
    });
    device_monitor_.setInterval(10000);
    connect(&device_monitor_,&QTimer::timeout,this,[this]{if(isVisible()&&!busy())launch("storage",{"--storage-overview"});});
    render();
}
HomePage::~HomePage(){
    QObject::disconnect(&task_,nullptr,this,nullptr);
    if(mode_=="scan")quick_scan_authority::release(scan_run_);
    if(task_.state()!=QProcess::NotRunning){task_.kill();task_.waitForFinished(1000);}
}
bool HomePage::busy()const{return task_.state()!=QProcess::NotRunning;}
void HomePage::launch(const QString& mode,const QStringList& arguments){
    if(busy())return;
    mode_=mode;discarded_=false;output_.clear();refresh_->setEnabled(false);cancel_->setVisible(mode=="scan");
    task_.setStandardErrorFile(QProcess::nullDevice());
    timeout_.start(mode=="scan"?75000:12000);
    task_.start(QCoreApplication::applicationFilePath(),arguments);
}
void HomePage::refresh(){
    if(busy())return;
    scan_status_->setText("Reading storage information...");
    launch("storage",{"--storage-overview"});
}
void HomePage::first_launch(){
    device_monitor_.start();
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
    auto* panel=new AccessPanel(candidates,approved_,quick_scan_authority::automatic(current_grant),parent);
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
    if(!quick_scan_authority::save(bound,automatic)){scan_status_->setText("Access preferences could not be saved");return;}
    approved_=bound.keys();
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
    if(quick_scan_authority::automatic(legacy)||!quick_scan_authority::automatic(consent))return false;
    consent["automatic"]=false;
    if(quick_scan_authority::automatic(consent))return false;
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
    startup_scan_.stop();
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
    if(!approved_.isEmpty()&&quick_scan_authority::automatic(quick_scan_authority::load()))startup_scan_.start(300);
}
void HomePage::scan(){
    startup_scan_.stop();
    if(busy())return;
    if(approved_.isEmpty()){configure();if(approved_.isEmpty())return;startup_scan_.stop();}
    scan_authorized(false);
}
void HomePage::scan_authorized(bool automatic){
    if(busy()||approved_.isEmpty())return;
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
    request_=QJsonDocument(request).toJson(QJsonDocument::Compact);
    scan_result_={};last_scan_time_.clear();render();scan_status_->setText("Scanning...");
    scan_status_->setToolTip(unavailable?"Scanning available approved locations":"Scanning approved locations");
    launch("scan",{"--quick-scan"});
}
void HomePage::finish(bool success){
    timeout_.stop();
    const auto tail=task_.readAllStandardOutput();
    if(output_.size()+tail.size()>256*1024)discarded_=true;else output_+=tail;
    const auto response_payload=std::exchange(output_,QByteArray{});
    request_.fill(0);request_.clear();
    refresh_->setEnabled(true);cancel_->hide();
    const bool live=mode_!="scan"||quick_scan_authority::live(scan_generation_,scan_run_);
    if(mode_=="scan")quick_scan_authority::release(scan_run_);
    if(discarded_)return;
    if(!live){
        clear_scan_results();render();scan_status_->setText("Scan access revoked");return;
    }
    const auto report=QJsonDocument::fromJson(response_payload).object();
    if(!success||response_payload.size()>256*1024||report.isEmpty()){
        if(mode_=="scan")scan_status_->setText("Quick Scan failed; no results published");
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
            if(!same){clear_scan_results();results_invalidated=true;scan_status_->setText("Storage changed; run Quick Scan again");break;}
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
        if((nav_signature(prior_devices)!=nav_signature(devices_)||prior_selection!=selected_volume_)&&navigation_changed_)navigation_changed_();
    }else{
        const auto volumes=report.value("volumes").toObject();
        bool valid=report.value("run_id").toString()==scan_run_&&report.value("generation").toString()==scan_generation_&&valid_types(report.value("types").toArray())&&report.value("complete").isBool()&&
            report.value("errors").toInteger(-1)>=0&&report.value("skipped").toInteger(-1)>=0&&
            report.value("large_files").toInteger(-1)>=0&&report.value("large_bytes").toInteger(-1)>=0&&quick_scan::valid_volume_distributions(report);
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
        if(!valid){scan_status_->setText("Invalid scan result; no results published");return;}
        scan_result_=report;
#ifdef Q_OS_WIN
        for(const auto& root:approved_)if(quick_scan_authority::load().value("roots").toObject().value(root).toString()!=quick_scan::root_identity(root)){
            scan_result_["complete"]=false;break;
        }
#endif
        last_scan_time_=QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");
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
void HomePage::render(){
    clear_layout(devices_layout_);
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
        auto* number=plain_label(value,"storageValue");number->setToolTip(tooltip);column->addWidget(number);
        metric_row->addLayout(column,1);
    };
    metric("Capacity",capacity_sum?bytes_text(capacity_sum):"—","Identified volumes",DesktopGlyph::Archive);
    metric("Used",capacity_sum?bytes_text(used):"—",capacity_sum?QString::number(100.0*static_cast<double>(used)/static_cast<double>(capacity_sum),'f',1)+"% used":QString(),DesktopGlyph::Files);
    metric("Free",capacity_sum?bytes_text(free_sum):"—",capacity_sum?QString::number(100.0*static_cast<double>(free_sum)/static_cast<double>(capacity_sum),'f',1)+"% free":QString(),DesktopGlyph::Archive);
    if(scanned)metric("Scanned media",size_text,count_text(file_count)+" files · "+(complete?"Complete":"Partial"),DesktopGlyph::Image);
    metric_layout->addLayout(metric_row);devices_layout_->addWidget(metrics,0);
    if(!all&&!scanned){
        auto* row=new QHBoxLayout;row->setSpacing(8);
        QVBoxLayout* usage_layout{};auto* usage_panel=dashboard_card("storagePanel",usage_layout);
        section_heading(usage_layout,"Disk utilization",DesktopGlyph::Archive);
        auto* usage_line=new QHBoxLayout;usage_line->setSpacing(24);
        auto* capacity_ring=new storage_charts::CapacityRing(capacity_sum,free_sum,capacity_sum?bytes_text(used):QString("—"));
        capacity_ring->setFixedSize(150,150);usage_line->addWidget(capacity_ring,0,Qt::AlignVCenter);
        auto* facts=new QFormLayout;facts->setVerticalSpacing(7);
        facts->addRow(plain_label("Used"),plain_label(capacity_sum?bytes_text(used):QString("—"),"storageLegendValue"));
        facts->addRow(plain_label("Free"),plain_label(capacity_sum?bytes_text(free_sum):QString("—"),"storageLegendValue"));
        if(!visible_volumes.isEmpty())facts->addRow(plain_label("File system"),plain_label(visible_volumes.first().toObject().value("filesystem").toString(),"storageLegendValue"));
        usage_line->addLayout(facts,1);usage_layout->addLayout(usage_line,1);row->addWidget(usage_panel,6);
        QVBoxLayout* state_layout{};auto* state_panel=dashboard_card("storagePanel",state_layout);state_panel->setObjectName("storageUnavailablePanel");
        section_heading(state_layout,"Media analysis",DesktopGlyph::Image);
        const bool authorized=has_grant(selected_volume_);
        auto* state=plain_label(authorized?"Ready to scan":"Access required","storageValue");state_layout->addWidget(state);
        auto* instruction=plain_label(authorized?"No media has been scanned on this volume.":"Choose folders to analyze in Privacy & Access.","storageMetricLabel");instruction->setWordWrap(true);state_layout->addWidget(instruction);state_layout->addStretch();
        auto* action=new QPushButton(authorized?"Scan approved folders":"Privacy & Access");
        action->setObjectName(authorized?"homeQuickScan":"homePrivacy");action->setProperty("role","primary");
        connect(action,&QPushButton::clicked,this,[this,authorized]{if(authorized)scan();else configure();});
        state_layout->addWidget(action,0,Qt::AlignLeft);
        row->addWidget(state_panel,4);devices_layout_->addLayout(row,1);return;
    }
    auto* middle=new QHBoxLayout;middle->setSpacing(7);
    const QStringList category_names{"Images","Videos","Audio"};
    if(scanned){
    QVBoxLayout* distribution_layout{};
    auto* distribution=dashboard_card("storagePanel",distribution_layout);
    distribution->setToolTip("Media from approved folders only; logical sizes are not allocated disk usage.");
    section_heading(distribution_layout,"Scanned media",DesktopGlyph::Image);
    auto* dist_content=new QHBoxLayout;dist_content->setSpacing(8);
    auto* ring=new storage_charts::Distribution(category_sizes,scanned?size_text:"—",scanned?(complete?"Scanned":"Partial"):QString(),scanned);
    ring->setMaximumSize(164,164);dist_content->addWidget(ring,1,Qt::AlignVCenter);
    auto* legend=new QGridLayout;legend->setHorizontalSpacing(8);legend->setVerticalSpacing(5);
    for(int i=0;i<3;++i){
        auto* swatch=new QFrame;swatch->setFixedSize(8,8);swatch->setStyleSheet("background:"+storage_charts::media_category_colors[static_cast<std::size_t>(i)].name()+";border-radius:4px;");
        legend->addWidget(swatch,i,0);legend->addWidget(plain_label(category_names[i]),i,1);
        const auto value=scanned?bytes_text(types[i].toObject().value("bytes").toInteger()):QString("—");
        const auto percent=scanned&&distribution_total>0?QString::number(100.0*category_sizes[static_cast<std::size_t>(i)]/distribution_total,'f',1)+"%":QString("—");
        legend->addWidget(plain_label(value,"storageLegendValue"),i,2,Qt::AlignRight);
        legend->addWidget(plain_label(percent,"storageSubtle"),i,3,Qt::AlignRight);
    }
    auto* legend_holder=new QWidget;legend_holder->setLayout(legend);legend_holder->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Maximum);
    dist_content->addWidget(legend_holder,2,Qt::AlignVCenter);distribution_layout->addLayout(dist_content,1);
    middle->addWidget(distribution,6);
    }
    if(all){
        if(scanned){
        QVBoxLayout* insight_layout{};
        auto* insights=dashboard_card("storagePanel",insight_layout);insights->setObjectName("storageInsightsPanel");
        section_heading(insight_layout,"Media insights",DesktopGlyph::Review);
        auto* insight_form=new QFormLayout;insight_form->setVerticalSpacing(8);
        const auto insight=[&](const QString& key,const QString& value){insight_form->addRow(plain_label(key),plain_label(value,"storageLegendValue"));};
        const auto largest=std::max_element(category_sizes.begin(),category_sizes.end())-category_sizes.begin();
        insight("Top category",scanned&&distribution_total>0?category_names[static_cast<qsizetype>(largest)]:QString("—"));
        insight("Files",scanned?count_text(file_count):QString("—"));
        insight("Large files",scanned?count_text(observed.value("large_files").toInteger())+" · "+bytes_text(observed.value("large_bytes").toInteger()):QString("—"));
        insight("Last scan",scanned?last_scan_time_.right(5):QString("—"));
        if(review_candidate_bytes_>=0)insight("Duplicate candidates",bytes_text(review_candidate_bytes_));
        insight_layout->addLayout(insight_form);insight_layout->addStretch();middle->addWidget(insights,4);
        }else{
            QVBoxLayout* state_layout{};auto* state=dashboard_card("storagePanel",state_layout);
            state->setObjectName("storageUnavailablePanel");
            section_heading(state_layout,"Storage usage",DesktopGlyph::Archive);
            auto* usage_row=new QHBoxLayout;usage_row->setSpacing(20);
            auto* ring=new storage_charts::CapacityRing(capacity_sum,free_sum,capacity_sum?bytes_text(used):QString("—"));
            ring->setFixedSize(130,130);usage_row->addWidget(ring,0,Qt::AlignVCenter);
            auto* usage_facts=new QVBoxLayout;usage_facts->setSpacing(6);
            usage_facts->addStretch();
            usage_facts->addWidget(plain_label(capacity_sum?QString::number(100.0*static_cast<double>(used)/static_cast<double>(capacity_sum),'f',1)+"% used":QString("Storage unavailable"),"storageValue"));
            usage_facts->addWidget(plain_label("Across available volumes","storageMetricLabel"));
            usage_facts->addStretch();usage_row->addLayout(usage_facts,1);
            state_layout->addLayout(usage_row,1);middle->addWidget(state,6);
        }
        QVBoxLayout* actions_layout{};auto* actions=dashboard_card("storagePanel",actions_layout);actions->setObjectName("storageActionsPanel");
        section_heading(actions_layout,"Quick actions",DesktopGlyph::Scan);
        const auto add_action=[&](const QString& title,const QString& name,DesktopGlyph glyph,const std::function<void()>& handler){
            auto* button=new QPushButton(desktop_icon(glyph,QColor("#771719")),title);
            button->setObjectName(name);button->setProperty("storageAction",true);button->setMinimumHeight(30);
            button->setEnabled(static_cast<bool>(handler));
            connect(button,&QPushButton::clicked,this,[this,handler]{if(handler)QTimer::singleShot(0,this,handler);});
            actions_layout->addWidget(button);
        };
        add_action(approved_.isEmpty()?"Privacy & Access":"Quick Scan",approved_.isEmpty()?"homePrivacy":"homeQuickScan",
            DesktopGlyph::Scan,approved_.isEmpty()?open_access_:std::function<void()>([this]{scan();}));
        add_action("Open Library","homeOpenLibrary",DesktopGlyph::Folder,open_library_);
        if(scanned)add_action("View Duplicates","homeOpenReview",DesktopGlyph::Duplicate,open_review_);
        if(scanned)add_action("Large Files","homeLargeFiles",DesktopGlyph::Files,[this]{show_large_files();});
        actions_layout->addStretch();middle->addWidget(actions,scanned?3:4);
        devices_layout_->addLayout(middle,1);
    }else{
        QVBoxLayout* size_layout{};
        auto* size_panel=dashboard_card("storagePanel",size_layout);size_panel->setObjectName("storageSizePanel");
        size_panel->setToolTip("File sizes and shares within scanned, approved folders; not whole-drive usage.");
        auto* size_header=new QHBoxLayout;size_header->addWidget(plain_label("File size distribution","storageSection"),1);
        auto* filter=new QComboBox;filter->setObjectName("storageSizeFilter");filter->addItems(QStringList{"All media","Images","Videos","Audio"});
        filter->setCurrentIndex(size_family_);filter->setToolTip("Filter size distribution by media type");
        size_header->addWidget(filter);size_layout->addLayout(size_header);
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
        long double selected_total=0;
        if(has_distribution)for(int family=0;family<3;++family){
            if(size_family_&&size_family_!=family+1)continue;
            const auto items=families[family].toArray();
            for(std::size_t band=0;band<quick_scan::size_band_count;++band){
                const auto entry=items[static_cast<qsizetype>(band)].toObject();
                const auto amount=static_cast<quint64>(entry.value("bytes").toInteger());
                counts[band]+=entry.value("files").toInteger();
                if(amount>std::numeric_limits<quint64>::max()-sizes[band])size_overflows[band]=true;
                else if(!size_overflows[band])sizes[band]+=amount;
                selected_total+=static_cast<long double>(amount);
            }
        }
        for(std::size_t band=0;band<quick_scan::size_band_count;++band){
            const int row=static_cast<int>(band)+1;
            histogram->addWidget(plain_label(bands[static_cast<qsizetype>(band)]),row,0);
            auto* bar=new QProgressBar;bar->setObjectName("storageSizeBar");bar->setRange(0,1000);bar->setTextVisible(false);bar->setFixedHeight(7);
            bar->setValue(has_distribution&&selected_total>0&&!size_overflows[band]?qRound(1000.0*static_cast<double>(static_cast<long double>(sizes[band])/selected_total)):0);
            bar->setToolTip(!has_distribution?"Not scanned":size_overflows[band]?"Over limit":selected_total>0?QString::number(100.0*static_cast<double>(static_cast<long double>(sizes[band])/selected_total),'f',1)+"%":"0%");
            histogram->addWidget(bar,row,1);
            auto* count_label=plain_label(has_distribution?count_text(counts[band]):QString("—"),"storageLegendValue");
            count_label->setObjectName("storageBandCount"+QString::number(row));histogram->addWidget(count_label,row,2,Qt::AlignRight);
            const auto size_label=!has_distribution?QString("—"):(size_overflows[band]||sizes[band]>static_cast<quint64>(std::numeric_limits<qint64>::max()))?QString("Over limit"):bytes_text(static_cast<qint64>(sizes[band]));
            auto* amount_label=plain_label(size_label,"storageLegendValue");amount_label->setObjectName("storageBandBytes"+QString::number(row));
            histogram->addWidget(amount_label,row,3,Qt::AlignRight);
        }
        auto* histogram_holder=new QWidget;histogram_holder->setLayout(histogram);histogram_holder->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Maximum);
        size_layout->addWidget(histogram_holder,0,Qt::AlignVCenter);size_layout->addStretch();
        connect(filter,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int index){
            size_family_=qBound(0,index,3);QTimer::singleShot(0,this,[this]{render();});
        });
        middle->addWidget(size_panel,7);devices_layout_->addLayout(middle,2);
        QVBoxLayout* details_layout{};
        auto* details=dashboard_card("storagePanel",details_layout);details->setObjectName("storageMediaDetails");
        auto* details_header=new QHBoxLayout;details_header->addWidget(plain_label("Media breakdown","storageSection"),1);
        details_layout->addLayout(details_header);
        auto* comparison=new QGridLayout;comparison->setHorizontalSpacing(9);comparison->setVerticalSpacing(4);
        comparison->setColumnStretch(0,2);comparison->setColumnStretch(1,2);comparison->setColumnStretch(2,2);comparison->setColumnStretch(3,2);
        const QStringList headers{"Type","Files","Total size","Average size","≥ 1 GiB"};
        for(int column=0;column<headers.size();++column)comparison->addWidget(plain_label(headers[column],"storageSubtle"),0,column);
        for(int family=0;family<3;++family){
            const int row=family+1;
            const auto entry=scanned?types[family].toObject():QJsonObject{};
            const auto count=entry.value("files").toInteger(),bytes=entry.value("bytes").toInteger();
            qint64 large_count=0;
            if(has_distribution){const auto items=families[family].toArray();for(int band=4;band<6;++band)large_count+=items[band].toObject().value("files").toInteger();}
            comparison->setRowStretch(row,1);
            comparison->addWidget(plain_label(category_names[family],"storageVolumeName"),row,0);
            comparison->addWidget(plain_label(scanned?count_text(count):QString("—")),row,1);
            comparison->addWidget(plain_label(scanned?bytes_text(bytes):QString("—")),row,2);
            comparison->addWidget(plain_label(scanned&&count?bytes_text(bytes/count):QString("—")),row,3);
            comparison->addWidget(plain_label(has_distribution?count_text(large_count):QString("—")),row,4);
        }
        details_layout->addLayout(comparison,1);details->setToolTip("Logical media sizes from approved folders; not a full drive scan.");
        devices_layout_->addWidget(details,1);
        devices_layout_->addWidget(scan_health_card(complete,observed,last_scan_time_),0);
        return;
    }
    QVBoxLayout* volume_layout{};
    auto* volume_panel=dashboard_card("storagePanel",volume_layout);
    auto* volume_header=new QHBoxLayout;
    volume_header->addWidget(plain_label(all?"Volumes":"Volume details","storageSection"),1);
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
        table->setRowStretch(row,1);
        auto* name=plain_label(drive_name(volume),"storageVolumeName");name->setToolTip(name->text());table->addWidget(name,row,0);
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
    auto* lower=new QHBoxLayout;lower->setSpacing(7);lower->addWidget(volume_panel,scanned?6:1);
    if(scanned&&quick_scan::valid_size_distribution(observed)){
    QVBoxLayout* size_layout{};auto* sizes=dashboard_card("storagePanel",size_layout);sizes->setObjectName("storageAggregateSizes");
    section_heading(size_layout,"File sizes",DesktopGlyph::Files);
    auto* bars=new QGridLayout;bars->setHorizontalSpacing(8);bars->setVerticalSpacing(4);bars->setColumnStretch(1,1);
    const QStringList labels{"< 1 MiB","1–10 MiB","10–100 MiB","100 MiB–1 GiB","1–10 GiB","≥ 10 GiB"};
    const bool histogram_valid=true;
    const auto families=observed.value("size_distribution").toArray();
    for(int i=0;i<labels.size();++i){
        double amount=0; qint64 count=0;
        if(histogram_valid)for(const auto& family:families){const auto item=family.toArray()[i].toObject();amount+=static_cast<double>(item.value("bytes").toInteger());count+=item.value("files").toInteger();}
        bars->addWidget(plain_label(labels[i]),i,0);
        auto* bar=new QProgressBar;bar->setObjectName("storageSizeBar");bar->setRange(0,1000);bar->setTextVisible(false);bar->setFixedHeight(7);
        bar->setValue(histogram_valid&&distribution_total>0?qRound(1000.0*amount/distribution_total):0);bars->addWidget(bar,i,1);
        bars->addWidget(plain_label(histogram_valid?count_text(count):QString("—"),"storageLegendValue"),i,2,Qt::AlignRight);
    }
    size_layout->addLayout(bars);size_layout->addStretch();lower->addWidget(sizes,4);
    }
    devices_layout_->addLayout(lower,2);
    if(scanned){
        devices_layout_->addWidget(scan_health_card(complete,observed,last_scan_time_),0);
    }
}
bool HomePage::storage_dashboard_self_test(){
    HomePage page;
    for(int index=0;index<8;++index){
        const auto root=QString(QChar(static_cast<ushort>('C'+index)))+":/";
        page.devices_.append(QJsonObject{{"root",root},{"label","Fixture"},{"capacity",1000},{"free",250},
            {"volume_id",QString("fixture-%1").arg(index)},{"filesystem","NTFS"}});
    }
    page.render();
    if(page.heading_->text()!="All Storage"||page.findChild<QWidget*>("storageDistributionChart")||
        page.findChild<QScrollArea*>("homeStorageScroll")||page.findChild<QWidget*>("storageActivityChart")||
        (!page.findChild<QPushButton*>("homePrivacy")&&!page.findChild<QPushButton*>("homeQuickScan"))||page.findChild<QWidget*>("storageInsightsPanel")||!page.findChild<QWidget*>("storageActionsPanel")||page.findChild<QWidget*>("storageAggregateSizes")||page.findChild<QWidget*>("storageSizePanel")||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=5)return false;
    auto* next=page.findChild<QPushButton*>("storageNext");
    if(!next||!next->isEnabled())return false;
    next->click();QCoreApplication::processEvents();
    if(page.volume_page_!=1||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=3)return false;
    page.select_volume("E:/");
    if(page.heading_->text()!="Fixture (E:)"||!page.findChild<QWidget*>("storageUnavailablePanel")||page.findChild<QWidget*>("storageSizePanel")||!page.findChild<QWidget*>("storageCapacityChart")||(!page.findChild<QPushButton*>("homePrivacy")&&!page.findChild<QPushButton*>("homeQuickScan"))||!page.findChildren<QProgressBar*>("homeCapacityBar").isEmpty())return false;
    page.select_volume("X:/");if(page.selected_volume_!="E:/")return false;
    page.select_volume({});if(page.heading_->text()!="All Storage"||page.volume_page_!=0||
        page.findChildren<QWidget*>("storageDistributionChart").size()!=0)return false;
    page.set_review_summary(2,3,1234);
    if(page.review_candidate_bytes_!=1234||page.findChild<QWidget*>("storageActivityChart"))return false;
    page.scan_result_=QJsonObject{{"complete",true},{"large_files",1},{"large_bytes",1073741824},
        {"types",QJsonArray{QJsonObject{{"files",2},{"bytes",100}},QJsonObject{{"files",1},{"bytes",1073741824}},QJsonObject{{"files",4},{"bytes",200}}}}};
    page.last_scan_time_="2026-01-01 12:00";
    page.render();
    auto* chart=page.findChild<QWidget*>("storageDistributionChart");
    if(!chart||!page.findChild<QWidget*>("storageInsightsPanel")||!page.findChild<QWidget*>("storageScanHealth"))return false;
    chart->resize(200,160);if(chart->grab().isNull())return false;
    page.resize(1000,650);page.layout()->activate();page.show();QCoreApplication::processEvents();
    auto* content=page.findChild<QWidget*>("homeStorageContent");
    if(!content||content->geometry().bottom()>page.height()||page.height()>650)return false;
    quick_scan::Totals fixture;
    fixture.accumulate(1,100);fixture.accumulate(2,quick_scan::gib);fixture.accumulate(3,10*quick_scan::gib);
    page.scan_result_=fixture.json();const auto volume_result=fixture.json();
    page.scan_result_.insert("volumes",QJsonObject{{"E:/",volume_result}});
    if(!quick_scan::valid_volume_distributions(page.scan_result_))return false;
    auto mismatched=page.scan_result_;mismatched["volumes"]=QJsonObject{};
    if(quick_scan::valid_volume_distributions(mismatched))return false;
    page.select_volume("E:/");
    auto* combo=page.findChild<QComboBox*>("storageSizeFilter");
    if(!combo||!page.findChild<QWidget*>("storageMediaDetails")||page.findChild<QWidget*>("storageCapacityChart")||page.findChild<QWidget*>("storageAggregateSizes"))return false;
    combo->setCurrentIndex(2);QCoreApplication::processEvents();
    const auto* first_band=page.findChild<QLabel*>("storageBandCount1");
    const auto* fifth_band=page.findChild<QLabel*>("storageBandCount5");
    if(!first_band||!fifth_band||first_band->text()!=count_text(0)||fifth_band->text()!=count_text(1))return false;
    page.layout()->activate();QCoreApplication::processEvents();
    if(page.height()>650)return false;
    page.clear_scan_results();return page.scan_result_.isEmpty()&&page.last_scan_time_.isEmpty();
}
