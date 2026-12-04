#include "home.hpp"
#include "../components/icons.hpp"
#include "../services/quick_scan.hpp"
#include <QSettings>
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
public:
    AccessFolderCard(const QString& folder,bool selected,QWidget* owner=nullptr):QFrame(owner){
        setObjectName("accessFolderCard");
        auto* content_layout=new QVBoxLayout(this);content_layout->setContentsMargins(12,8,12,8);content_layout->setSpacing(3);
        const auto title=access_folder_name(folder);
        const auto native_path=QDir::toNativeSeparators(folder);
        choice_=new AccessFolderChoice(title,this);choice_->setObjectName("accessFolderChoice");
        choice_->setAccessibleName(title);choice_->setAccessibleDescription(native_path);
        choice_->setChecked(selected);
        content_layout->addWidget(choice_);
        auto* path_label=plain_label(native_path,"accessFolderPath");
        path_label->setWordWrap(true);path_label->setIndent(23);path_label->setToolTip(native_path);
        path_label->setAttribute(Qt::WA_TransparentForMouseEvents);
        content_layout->addWidget(path_label);
        setCursor(Qt::PointingHandCursor);
        connect(choice_,&QCheckBox::toggled,this,[this](bool checked){
            setProperty("selected",checked);style()->unpolish(this);style()->polish(this);update();
        });
        setProperty("selected",selected);
#ifdef Q_OS_WIN
        setEnabled(quick_scan::fixed_path(folder));
#else
        setEnabled(false);
#endif
        if(!isEnabled()){
            choice_->setChecked(false);setCursor(Qt::ArrowCursor);
            setToolTip("This location is not on a supported local fixed drive.");
        }
    }
    QCheckBox* choice()const{return choice_;}
protected:
    void mouseReleaseEvent(QMouseEvent* event)override{
        if(isEnabled()&&event->button()==Qt::LeftButton&&rect().contains(event->position().toPoint())){
            choice_->setFocus(Qt::MouseFocusReason);choice_->toggle();event->accept();return;
        }
        QFrame::mouseReleaseEvent(event);
    }
};
class AccessDialog final:public QDialog{
public:
    QList<QCheckBox*> checks;
    QPushButton* revoke_button{};
    QPushButton* allow_button{};
    QPushButton* dismiss_button{};
    AccessDialog(const QStringList& candidates,const QStringList& approved,bool first,QWidget* owner=nullptr):QDialog(owner){
        setObjectName("accessDialog");setWindowTitle("Privacy & Access");
        setWindowFlag(Qt::WindowContextHelpButtonHint,false);
        setMinimumWidth(520);
        auto* content_layout=new QVBoxLayout(this);content_layout->setContentsMargins(20,18,20,16);content_layout->setSpacing(12);
        auto* heading=new QHBoxLayout;heading->setSpacing(10);
        auto* glyph=new QLabel;
        glyph->setPixmap(desktop_icon(DesktopGlyph::Folder,QColor("#771719")).pixmap(30,30));
        heading->addWidget(glyph);
        heading->addWidget(plain_label("Choose folders","accessHeading"),1);
        content_layout->addLayout(heading);
        auto* intro=plain_label("Quick Scan reads file names and sizes in the folders you choose. It does not open, modify or upload media contents. Scans start only when you select Quick Scan.","accessIntro");
        intro->setWordWrap(true);content_layout->addWidget(intro);
        auto* folders=new QVBoxLayout;folders->setSpacing(6);
        for(const auto& folder:candidates){
            auto* card=new AccessFolderCard(folder,!first&&approved.contains(folder,Qt::CaseInsensitive),this);
            folders->addWidget(card);checks<<card->choice();
        }
        if(candidates.isEmpty())folders->addWidget(plain_label("No eligible folders are available.","accessIntro"));
        content_layout->addLayout(folders);
        auto* footer=new QHBoxLayout;footer->setSpacing(8);
        if(!first){
            revoke_button=new QPushButton("Revoke Access");revoke_button->setObjectName("accessRevoke");
            revoke_button->setAccessibleDescription("Revoke folder access and clear Quick Scan results");
            revoke_button->setAutoDefault(false);footer->addWidget(revoke_button);
        }
        footer->addStretch();
        dismiss_button=new QPushButton(first?"Skip":"Cancel");dismiss_button->setObjectName("accessDismiss");
        dismiss_button->setAutoDefault(false);footer->addWidget(dismiss_button);
        allow_button=new QPushButton(first?"Allow Access":"Save Changes");allow_button->setObjectName("accessAllow");
        allow_button->setProperty("role","primary");allow_button->setAutoDefault(false);footer->addWidget(allow_button);
        content_layout->addLayout(footer);
        connect(dismiss_button,&QPushButton::clicked,this,&QDialog::reject);
        connect(allow_button,&QPushButton::clicked,this,&QDialog::accept);
        const auto update_label=[this,first]{
            if(!first)return;
            bool any=false;
            for(const auto* check:checks)any=any||(check->isEnabled()&&check->isChecked());
            allow_button->setEnabled(any);
        };
        for(auto* check:checks)connect(check,&QCheckBox::toggled,this,update_label);
        update_label();
        dismiss_button->setFocus(Qt::OtherFocusReason);
    }
    QStringList selected_folders(const QStringList& candidates)const{
        QStringList selected;
        for(qsizetype i=0;i<checks.size();++i)if(checks[i]->isEnabled()&&checks[i]->isChecked())selected<<candidates[i];
        return selected;
    }
};
bool valid_types(const QJsonArray& types){
    if(types.size()!=3)return false;
    for(const auto& entry:types){
        const auto item=entry.toObject();
        if(item.value("files").toInteger(-1)<0||item.value("bytes").toInteger(-1)<0)return false;
    }
    return true;
}
}
HomePage::HomePage(QWidget* parent):QWidget(parent){
    setObjectName("homePage");
    const auto available=quick_scan::locations();
    const auto saved=quick_scan_authority::load().value("roots").toObject();
    for(const auto& path:saved.keys())
        if(available.contains(path,Qt::CaseInsensitive)&&!approved_.contains(path,Qt::CaseInsensitive))approved_<<path;
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(18,14,18,12);layout->setSpacing(10);
    auto* top=new QHBoxLayout;
    top->addWidget(plain_label("Storage","pageTitle"));top->addStretch();
    refresh_=new QPushButton("Refresh");refresh_->setObjectName("homeRefresh");
    scan_=new QPushButton("Quick Scan");scan_->setObjectName("homeQuickScan");scan_->setProperty("role","primary");
    scan_->setIcon(desktop_icon(DesktopGlyph::Scan,Qt::white));
    cancel_=new QPushButton("Cancel");cancel_->setObjectName("homeCancelScan");cancel_->hide();
    auto* access=new QPushButton("Privacy & Access");access->setObjectName("homePrivacy");
    top->addWidget(refresh_);top->addWidget(access);top->addWidget(scan_);top->addWidget(cancel_);layout->addLayout(top);
    summary_=plain_label("Storage information not loaded","homeSummary");layout->addWidget(summary_);
    auto* scroll=new QScrollArea;scroll->setObjectName("homeStorageScroll");scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
    auto* content=new QWidget;content->setObjectName("homeStorageContent");
    devices_layout_=new QVBoxLayout(content);devices_layout_->setContentsMargins(0,0,4,0);devices_layout_->setSpacing(8);
    scroll->setWidget(content);layout->addWidget(scroll,1);
    scan_status_=plain_label("Media usage not scanned","homeScanStatus");scan_status_->setWordWrap(true);layout->addWidget(scan_status_);
    connect(refresh_,&QPushButton::clicked,this,[this]{refresh();});
    connect(scan_,&QPushButton::clicked,this,[this]{scan();});
    connect(access,&QPushButton::clicked,this,[this]{configure();});
    connect(cancel_,&QPushButton::clicked,this,[this]{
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
        else summary_->setText("Storage request timed out; displayed values may be stale");});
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
            scan_result_={};approved_.clear();scan_generation_.clear();scan_run_.clear();render();
            scan_status_->setText(stopped?"Scan access revoked":"Stopping scan; termination not confirmed");
        }
    });
    access_monitor_.start();
    render();summary_->setText("Storage information not loaded");
}
HomePage::~HomePage(){
    QObject::disconnect(&task_,nullptr,this,nullptr);
    if(mode_=="scan")quick_scan_authority::release(scan_run_);
    if(task_.state()!=QProcess::NotRunning){task_.kill();task_.waitForFinished(1000);}
}
bool HomePage::busy()const{return task_.state()!=QProcess::NotRunning;}
void HomePage::launch(const QString& mode,const QStringList& arguments){
    if(busy())return;
    mode_=mode;discarded_=false;output_.clear();scan_->setEnabled(false);refresh_->setEnabled(false);cancel_->setVisible(mode=="scan");
    task_.setStandardErrorFile(QProcess::nullDevice());
    timeout_.start(mode=="scan"?75000:12000);
    task_.start(QCoreApplication::applicationFilePath(),arguments);
}
void HomePage::refresh(){
    if(busy())return;
    summary_->setText("Reading storage information...");
    launch("storage",{"--storage-overview"});
}
void HomePage::first_launch(){
    const auto prefs=quick_scan_authority::preferences();
    if(!prefs.value("quickScan/configured",false).toBool()||prefs.contains("quickScan/locations"))configure(true);
}
void HomePage::configure(bool first){
    const auto candidates=quick_scan::locations();
    AccessDialog dialog(candidates,approved_,first,this);
    if(dialog.revoke_button)connect(dialog.revoke_button,&QPushButton::clicked,&dialog,[this,&dialog]{revoke();dialog.reject();});
    if(dialog.exec()!=QDialog::Accepted){
        if(first)revoke();
        return;
    }
    const auto selected=dialog.selected_folders(candidates);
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
    if(!quick_scan_authority::save(bound)){scan_status_->setText("Access preferences could not be saved");return;}
    approved_=bound.keys();
}
bool HomePage::access_dialog_self_test(){
    const auto candidates=quick_scan::locations();
    AccessDialog first(candidates,candidates,true);
    if(first.windowTitle()!="Privacy & Access"||first.revoke_button||first.dismiss_button->text()!="Skip"||
        first.allow_button->text()!="Allow Access"||first.allow_button->isEnabled()||
        !first.selected_folders(candidates).isEmpty()||first.checks.size()!=candidates.size())return false;
    for(qsizetype i=0;i<first.checks.size();++i){
        auto* choice=first.checks[i];
        if(choice->isChecked()||choice->accessibleDescription()!=QDir::toNativeSeparators(candidates[i]))return false;
        if(choice->isEnabled()){
            choice->click();
            if(!first.allow_button->isEnabled()||first.selected_folders(candidates)!=QStringList{candidates[i]}||
                !choice->parentWidget()->property("selected").toBool())return false;
            choice->click();
            if(first.allow_button->isEnabled()||choice->parentWidget()->property("selected").toBool())return false;
        }
    }
    first.dismiss_button->click();
    if(first.result()!=QDialog::Rejected)return false;
    AccessDialog manage(candidates,candidates,false);
    if(!manage.revoke_button||manage.dismiss_button->text()!="Cancel"||
        manage.allow_button->text()!="Save Changes"||!manage.allow_button->isEnabled())return false;
    for(const auto* choice:manage.checks)if(choice->isEnabled()!=choice->isChecked())return false;
    manage.allow_button->click();
    return manage.result()==QDialog::Accepted;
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
    const bool cleared=quick_scan_authority::clear();
    const bool stopped=stop_scan();
    approved_.clear();scan_generation_.clear();scan_run_.clear();scan_result_={};output_.clear();
    render();
    scan_status_->setText(!cleared?"Could not persist access revocation":!stopped?"Stopping scan; termination not confirmed":"Media usage not scanned");
}
void HomePage::scan(){
    if(busy())return;
    if(approved_.isEmpty()){configure();if(approved_.isEmpty())return;}
    // Reconfirm current scope every time. A remembered preference is not
    // permission to scan automatically, or to scan a substituted drive.
    const auto grant=quick_scan_authority::load();
    const auto bound=grant.value("roots").toObject();
    QStringList roots;
    for(const auto& root:approved_){
#ifdef Q_OS_WIN
        if(!quick_scan::allowed(root,bound.keys())||!quick_scan::fixed_path(root)||
            bound.value(root).toString()!=quick_scan::root_identity(root)){
            revoke();scan_status_->setText("Location changed. Select scan access again.");return;
        }
#else
        Q_UNUSED(root);return;
#endif
        roots<<root;
    }
    // Collapse nested selected folders so a file is not counted twice.
    QStringList distinct;
    for(const auto& root:roots){
        bool nested=false;
        for(const auto& other:roots)
            if(root.compare(other,Qt::CaseInsensitive)!=0&&root.startsWith(other+"/",Qt::CaseInsensitive)){nested=true;break;}
        if(!nested)distinct<<root;
    }
    if(QMessageBox::question(this,"Quick Scan","Scan metadata in these folders only?\n\n"+distinct.join('\n'),
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
    if(busy()||approved_!=roots||quick_scan_authority::load()!=grant)return;
    const auto request=quick_scan_authority::request(grant,distinct);
    if(request.isEmpty()||!quick_scan_authority::issue(request)){scan_status_->setText("Could not issue scan permission");return;}
    scan_generation_=request.value("generation").toString();scan_run_=request.value("run_id").toString();
    request_=QJsonDocument(request).toJson(QJsonDocument::Compact);
    scan_result_={};render();scan_status_->setText("Scanning selected folders...");
    launch("scan",{"--quick-scan"});
}
void HomePage::finish(bool success){
    timeout_.stop();
    const auto tail=task_.readAllStandardOutput();
    if(output_.size()+tail.size()>256*1024)discarded_=true;else output_+=tail;
    const auto response_payload=std::exchange(output_,QByteArray{});
    request_.fill(0);request_.clear();
    scan_->setEnabled(true);refresh_->setEnabled(true);cancel_->hide();
    const bool live=mode_!="scan"||quick_scan_authority::live(scan_generation_,scan_run_);
    if(mode_=="scan")quick_scan_authority::release(scan_run_);
    if(discarded_)return;
    if(!live){
        scan_result_={};render();scan_status_->setText("Scan access revoked");return;
    }
    const auto report=QJsonDocument::fromJson(response_payload).object();
    if(!success||response_payload.size()>256*1024||report.isEmpty()){
        if(mode_=="scan")scan_status_->setText("Quick Scan failed; no results published");
        else summary_->setText("Storage refresh failed; displayed values may be stale");
        return;
    }
    if(mode_=="storage"){
        const auto list=report.value("devices").toArray();
        if(!report.value("devices").isArray()||list.size()>26){summary_->setText("Storage information unavailable");return;}
        QJsonArray checked;
        for(const auto& item:list){
            const auto d=item.toObject();const auto capacity=d.value("capacity").toInteger(-1),free=d.value("free").toInteger(-1);
            if(!QRegularExpression("^[A-Z]:/$").match(d.value("root").toString()).hasMatch()||capacity<=0||free<0||free>capacity){
                summary_->setText("Storage information unavailable");return;
            }
            checked.append(d);
        }
        devices_=checked;
        const auto previous=scan_result_.value("volumes").toObject();
        for(auto it=previous.begin();it!=previous.end();++it){
            bool same=false;
            for(const auto& item:devices_){const auto d=item.toObject();
                if(d.value("root").toString()==it.key()&&d.value("volume_id")==it.value().toObject().value("volume_id")){same=true;break;}}
            if(!same){scan_result_={};scan_status_->setText("Storage changed; run Quick Scan again");break;}
        }
        render();
    }else{
        const auto volumes=report.value("volumes").toObject();
        bool valid=report.value("run_id").toString()==scan_run_&&report.value("generation").toString()==scan_generation_&&valid_types(report.value("types").toArray())&&report.value("complete").isBool()&&
            report.value("errors").toInteger(-1)>=0&&report.value("skipped").toInteger(-1)>=0;
        for(auto it=volumes.begin();it!=volumes.end();++it){
            bool authorized=false;
            for(const auto& path:approved_)if(path.left(3).compare(it.key(),Qt::CaseInsensitive)==0){authorized=true;break;}
            valid=valid&&authorized&&!it.value().toObject().value("volume_id").toString().isEmpty()&&
#ifdef Q_OS_WIN
                it.value().toObject().value("volume_id").toString()==quick_scan::volume_key(it.key())&&
#endif

                valid_types(it.value().toObject().value("types").toArray());
        }
        if(!valid){scan_status_->setText("Invalid scan result; no results published");return;}
        scan_result_=report;render();
        const auto state=report.value("complete").toBool()?QString("Scan completed"):QString("Partial scan");
        scan_status_->setText(state+"  |  "+QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm")+
            "  |  "+count_text(report.value("skipped").toInteger())+" excluded, "+count_text(report.value("errors").toInteger())+" unavailable");
    }
}
void HomePage::render(){
    while(auto* item=devices_layout_->takeAt(0)){delete item->widget();delete item;}
    qint64 capacity_sum=0,free_sum=0;
    QSet<QString> counted_volumes;
    for(const auto& item:devices_){
        const auto d=item.toObject();
        const auto root=d.value("root").toString();
        const auto capacity=d.value("capacity").toInteger(),free=d.value("free").toInteger();
        const auto used=capacity-free;
        const auto identity=d.value("volume_id").toString();
        if(!identity.isEmpty()&&!counted_volumes.contains(identity)&&capacity_sum<=std::numeric_limits<qint64>::max()-capacity&&
            free_sum<=std::numeric_limits<qint64>::max()-free){
            counted_volumes.insert(identity);capacity_sum+=capacity;free_sum+=free;
        }
        auto* card=new QFrame;card->setObjectName("homeDrive");
        auto* box=new QVBoxLayout(card);box->setContentsMargins(13,10,13,10);box->setSpacing(6);
        auto* heading=new QHBoxLayout;
        auto* glyph=new QLabel;glyph->setPixmap(desktop_icon(DesktopGlyph::Archive,QColor("#771719")).pixmap(30,30));
        heading->addWidget(glyph);
        auto name=d.value("label").toString();if(name.isEmpty())name="Local disk";
        heading->addWidget(plain_label(name+" ("+root.left(2)+")","homeDriveTitle"),1);
        heading->addWidget(plain_label(d.value("filesystem").toString()+(d.value("removable").toBool()?"  |  Removable":"")));
        box->addLayout(heading);
        auto* progress=new QProgressBar;progress->setObjectName("homeCapacityBar");progress->setRange(0,1000);
        progress->setValue(qRound(1000.*static_cast<double>(used)/static_cast<double>(capacity)));progress->setTextVisible(false);progress->setFixedHeight(9);
        box->addWidget(progress);
        auto* stats=new QHBoxLayout;stats->addWidget(plain_label(bytes_text(used)+" used"));stats->addStretch();
        stats->addWidget(plain_label(bytes_text(free)+" free of "+bytes_text(capacity)));box->addLayout(stats);
        const auto types=scan_result_.value("volumes").toObject().value(root).toObject().value("types").toArray();
        if(valid_types(types)&&!d.value("volume_id").toString().isEmpty()&&
            scan_result_.value("volumes").toObject().value(root).toObject().value("volume_id")==d.value("volume_id")){
            auto* media=new QHBoxLayout;
            const QStringList names{"Images","Videos","Audio"};
            for(int i=0;i<3;++i){
                const auto record=types[i].toObject();
                auto* label=plain_label(names[i]+"  "+bytes_text(record.value("bytes").toInteger())+
                    "  ("+count_text(record.value("files").toInteger())+")");
                media->addWidget(label,1);
            }
            box->addLayout(media);
        }
        devices_layout_->addWidget(card);
    }
    summary_->setText(devices_.isEmpty()?"No accessible local volumes":counted_volumes.isEmpty()?
        QString::number(devices_.size())+" accessible drives":QString::number(counted_volumes.size())+
        " identified volumes  |  "+bytes_text(capacity_sum-free_sum)+" used  |  "+bytes_text(free_sum)+" free");
    if(!scan_result_.isEmpty()){
        const auto types=scan_result_.value("types").toArray();
        if(valid_types(types)){
            auto* media=new QFrame;media->setObjectName("homeDrive");
            auto* layout=new QVBoxLayout(media);layout->setContentsMargins(13,10,13,10);
            layout->addWidget(plain_label("Scanned media (logical file size)","homeDriveTitle"));
            auto* row=new QHBoxLayout;const QStringList names{"Images","Videos","Audio"};
            for(int i=0;i<3;++i){
                const auto record=types[i].toObject();
                row->addWidget(plain_label(names[i]+"\n"+bytes_text(record.value("bytes").toInteger())+
                    "  |  "+count_text(record.value("files").toInteger())+" files"),1);
            }
            layout->addLayout(row);devices_layout_->addWidget(media);
        }
    }
    devices_layout_->addStretch();
}
