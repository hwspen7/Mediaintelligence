#include "home.hpp"
#include "../components/icons.hpp"
#include "../components/storage_charts.hpp"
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
        setEnabled(quick_scan::fixed_path(folder)&&!quick_scan::root_identity(folder).isEmpty());
#else
        setEnabled(false);
#endif
        if(!isEnabled()){
            choice_->setChecked(false);setCursor(Qt::ArrowCursor);
            setToolTip("This folder is unavailable or cannot be safely verified on a local fixed drive.");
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
    QCheckBox* automatic_choice{};
    QPushButton* revoke_button{};
    QPushButton* allow_button{};
    QPushButton* dismiss_button{};
    AccessDialog(const QStringList& candidates,const QStringList& approved,bool first,bool automatic_enabled,QWidget* owner=nullptr):QDialog(owner){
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
        auto* intro=plain_label("Quick Scan reads file names and sizes in the folders you allow. It does not open, modify or upload media contents.","accessIntro");
        intro->setWordWrap(true);content_layout->addWidget(intro);
        auto* folders=new QVBoxLayout;folders->setSpacing(6);
        for(const auto& folder:candidates){
            auto* card=new AccessFolderCard(folder,approved.contains(folder,Qt::CaseInsensitive),this);
            folders->addWidget(card);checks<<card->choice();
        }
        if(candidates.isEmpty())folders->addWidget(plain_label("No eligible folders are available.","accessIntro"));
        content_layout->addLayout(folders);
        automatic_choice=new QCheckBox("Scan approved folders when MediaIntelligence opens",this);
        automatic_choice->setObjectName("automaticScanConsent");
        automatic_choice->setChecked(automatic_enabled);
        content_layout->addWidget(automatic_choice);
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
    const auto available=quick_scan::locations();
    const auto saved=quick_scan_authority::load().value("roots").toObject();
    for(const auto& path:saved.keys())
        if(available.contains(path,Qt::CaseInsensitive)&&!approved_.contains(path,Qt::CaseInsensitive))approved_<<path;
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(14,10,14,8);layout->setSpacing(7);
    auto* top=new QHBoxLayout;
    heading_=plain_label("All Storage","pageTitle");top->addWidget(heading_);top->addStretch();
    refresh_=new QPushButton("Refresh");refresh_->setObjectName("homeRefresh");
    scan_=new QPushButton("Quick Scan");scan_->setObjectName("homeQuickScan");scan_->setProperty("role","primary");
    scan_->setIcon(desktop_icon(DesktopGlyph::Scan,Qt::white));
    cancel_=new QPushButton("Cancel");cancel_->setObjectName("homeCancelScan");cancel_->hide();
    auto* access=new QPushButton("Access");access->setObjectName("homePrivacy");
    top->addWidget(refresh_);top->addWidget(access);top->addWidget(scan_);top->addWidget(cancel_);layout->addLayout(top);
    auto* content=new QWidget;content->setObjectName("homeStorageContent");
    devices_layout_=new QVBoxLayout(content);devices_layout_->setContentsMargins(0,0,0,0);devices_layout_->setSpacing(7);
    layout->addWidget(content,1);
    scan_status_=plain_label(QString(),"homeScanStatus");scan_status_->setFixedHeight(18);layout->addWidget(scan_status_);
    connect(refresh_,&QPushButton::clicked,this,[this]{refresh();});
    connect(scan_,&QPushButton::clicked,this,[this]{scan();});
    connect(access,&QPushButton::clicked,this,[this]{if(open_access_)open_access_();else configure();});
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
    mode_=mode;discarded_=false;output_.clear();scan_->setEnabled(false);refresh_->setEnabled(false);cancel_->setVisible(mode=="scan");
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
    auto prefs=quick_scan_authority::preferences();
    prefs.sync();
    const auto grant=quick_scan_authority::load();
    if(!prefs.value("quickScan/configured",false).toBool()||prefs.contains("quickScan/locations"))configure(true);
    else if(!grant.isEmpty()&&!grant.contains("automatic")&&!prefs.value("quickScan/autoPrompted",false).toBool()){
        // Existing manual consent is not consent to a startup scan.
        configure(false);
        prefs.setValue("quickScan/autoPrompted",true);prefs.sync();
    }
    queue_automatic_scan();
}
void HomePage::configure(bool first){
    startup_scan_.stop();
    const auto candidates=quick_scan::locations();
    const auto current_grant=quick_scan_authority::load();
    // First-run recommendations are selected, but no grant is written until
    // the user explicitly presses Allow Access. Skip preserves default deny.
    AccessDialog dialog(candidates,first?candidates:approved_,first,
        first||(!current_grant.isEmpty()&&!current_grant.contains("automatic"))||quick_scan_authority::automatic(current_grant),this);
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
    if(!quick_scan_authority::load().isEmpty()){scan_status_->setText("Could not replace prior access safely");return;}
    if(!quick_scan_authority::save(bound,dialog.automatic_choice->isChecked())){scan_status_->setText("Access preferences could not be saved");return;}
    approved_=bound.keys();
    queue_automatic_scan();
}
bool HomePage::access_dialog_self_test(){
    const auto candidates=quick_scan::locations();
    AccessDialog first(candidates,candidates,true,true);
    if(first.windowTitle()!="Privacy & Access"||first.revoke_button||first.dismiss_button->text()!="Skip"||
        first.allow_button->text()!="Allow Access"||!first.automatic_choice->isChecked()||
        first.checks.size()!=candidates.size())return false;
    QStringList eligible;
    for(qsizetype i=0;i<first.checks.size();++i){
        auto* choice=first.checks[i];
        if(choice->accessibleDescription()!=QDir::toNativeSeparators(candidates[i])||
            choice->isEnabled()!=choice->isChecked())return false;
        if(choice->isEnabled()){eligible<<candidates[i];choice->click();}
    }
    if(first.allow_button->isEnabled()||!first.selected_folders(candidates).isEmpty())return false;
    for(auto* choice:first.checks)if(choice->isEnabled())choice->click();
    if(first.selected_folders(candidates)!=eligible||first.allow_button->isEnabled()!=!eligible.isEmpty())return false;
    first.dismiss_button->click();
    if(first.result()!=QDialog::Rejected)return false;
    AccessDialog manage(candidates,candidates,false,false);
    if(!manage.revoke_button||manage.dismiss_button->text()!="Cancel"||
        manage.allow_button->text()!="Save Changes"||!manage.allow_button->isEnabled()||manage.automatic_choice->isChecked())return false;
    for(const auto* choice:manage.checks)if(choice->isEnabled()!=choice->isChecked())return false;
    manage.automatic_choice->click();
    manage.allow_button->click();
    if(manage.result()!=QDialog::Accepted||!manage.automatic_choice->isChecked())return false;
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
    if(busy()||approved_!=roots||quick_scan_authority::load()!=grant)return;
    const auto request=quick_scan_authority::request(grant,distinct);
    if(request.isEmpty()||!quick_scan_authority::issue(request)){scan_status_->setText("Could not issue scan permission");return;}
    scan_generation_=request.value("generation").toString();scan_run_=request.value("run_id").toString();
    request_=QJsonDocument(request).toJson(QJsonDocument::Compact);
    scan_result_={};last_scan_time_.clear();render();scan_status_->setText("Scanning approved folders...");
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
#ifdef Q_OS_WIN
        if(!scan_result_.isEmpty()){
            const auto grants=quick_scan_authority::load().value("roots").toObject();
            bool scope_matches=!grants.isEmpty();
            for(auto grant=grants.begin();grant!=grants.end();++grant){
                bool matches=false;
                const auto drive=grant.key().left(3).toUpper();
                const auto identity=quick_scan::identity_volume(grant.value().toString());
                for(const auto& entry:devices_){
                    const auto volume=entry.toObject();
                    if(volume.value("root").toString()==drive&&volume.value("volume_id").toString()==identity){matches=true;break;}
                }
                scope_matches=scope_matches&&matches;
            }
            if(!scope_matches){clear_scan_results();results_invalidated=true;scan_status_->setText("Storage changed; run Quick Scan again");}
        }
#endif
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
            report.value("large_files").toInteger(-1)>=0&&report.value("large_bytes").toInteger(-1)>=0;
        for(auto it=volumes.begin();it!=volumes.end();++it){
            bool authorized=false;
            for(const auto& path:approved_)if(path.left(3).compare(it.key(),Qt::CaseInsensitive)==0){authorized=true;break;}
            valid=valid&&authorized&&!it.value().toObject().value("volume_id").toString().isEmpty()&&
#ifdef Q_OS_WIN
                it.value().toObject().value("volume_id").toString()==quick_scan::volume_key(it.key())&&
#endif

                valid_types(it.value().toObject().value("types").toArray())&&
                it.value().toObject().value("large_files").toInteger(-1)>=0&&
                it.value().toObject().value("large_bytes").toInteger(-1)>=0&&it.value().toObject().value("complete").isBool();
        }
        if(!valid){scan_status_->setText("Invalid scan result; no results published");return;}
        scan_result_=report;last_scan_time_=QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");
        render();
        const auto state=report.value("complete").toBool()?QString("Scan completed"):QString("Partial scan");
        scan_status_->setText(state+"  ·  "+count_text(report.value("skipped").toInteger())+" excluded  ·  "+count_text(report.value("errors").toInteger())+" unavailable");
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
    selected_volume_=root;volume_page_=0;render();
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
    scan_->setToolTip("Scan all approved folders. The sidebar changes the view, not the approved scope.");
    const auto observed=all?scan_result_:scan_result_.value("volumes").toObject().value(selected_volume_).toObject();
    const auto types=observed.value("types").toArray();
    const bool scanned=valid_types(types);
    const bool complete=scanned&&observed.value("complete").toBool();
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
    metric("Scanned media",scanned?size_text:"—",scanned?count_text(file_count)+" files · "+(complete?"Complete":"Partial"):"Approved folders only; not scanned",DesktopGlyph::Image);
    metric_layout->addLayout(metric_row);devices_layout_->addWidget(metrics,0);
    auto* middle=new QHBoxLayout;middle->setSpacing(7);
    QVBoxLayout* distribution_layout{};
    auto* distribution=dashboard_card("storagePanel",distribution_layout);
    section_heading(distribution_layout,"Media distribution",DesktopGlyph::Image);
    auto* dist_content=new QHBoxLayout;dist_content->setSpacing(8);
    auto* ring=new storage_charts::Distribution(category_sizes,scanned?size_text:"—",scanned?(complete?"Scanned":"Partial"):QString(),scanned);
    dist_content->addWidget(ring,1);
    auto* legend=new QGridLayout;legend->setHorizontalSpacing(8);legend->setVerticalSpacing(5);
    const QStringList category_names{"Images","Videos","Audio"};
    for(int i=0;i<3;++i){
        auto* swatch=new QFrame;swatch->setFixedSize(8,8);swatch->setStyleSheet("background:"+storage_charts::media_category_colors[static_cast<std::size_t>(i)].name()+";border-radius:4px;");
        legend->addWidget(swatch,i,0);legend->addWidget(plain_label(category_names[i]),i,1);
        const auto value=scanned?bytes_text(types[i].toObject().value("bytes").toInteger()):QString("—");
        const auto percent=scanned&&distribution_total>0?QString::number(100.0*category_sizes[static_cast<std::size_t>(i)]/distribution_total,'f',1)+"%":QString("—");
        legend->addWidget(plain_label(value,"storageLegendValue"),i,2,Qt::AlignRight);
        legend->addWidget(plain_label(percent,"storageSubtle"),i,3,Qt::AlignRight);
    }
    dist_content->addLayout(legend,2);distribution_layout->addLayout(dist_content,1);
    middle->addWidget(distribution,6);
    QVBoxLayout* insight_layout{};
    auto* insights=dashboard_card("storagePanel",insight_layout);
    section_heading(insight_layout,"Media insights",DesktopGlyph::Review);
    auto* insight_form=new QFormLayout;insight_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);insight_form->setVerticalSpacing(6);
    const auto insight=[&](const QString& name,const QString& value){auto* field=plain_label(value,"storageInsightValue");insight_form->addRow(plain_label(name),field);};
    insight("Files",scanned?count_text(file_count):QString("—"));
    insight("Large files (≥ 1 GiB)",scanned?count_text(observed.value("large_files").toInteger())+" · "+bytes_text(observed.value("large_bytes").toInteger()):QString("—"));
    if(all&&review_candidate_bytes_>=0)insight("Duplicate candidates",bytes_text(review_candidate_bytes_));
    insight("Last scan",scanned?last_scan_time_:QString("—"));
    auto* scope=plain_label("Approved folders","storageSubtle");scope->setToolTip("Media statistics include only approved folders. They are not full-volume totals.");
    insight_form->addRow(plain_label("Scope"),scope);
    insight_layout->addLayout(insight_form,1);
    middle->addWidget(insights,4);devices_layout_->addLayout(middle,1);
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
    const QStringList columns{"Volume","Format","Usage","Used","Free","Scan"};
    for(int column=0;column<columns.size();++column)table->addWidget(plain_label(columns[column],"storageSubtle"),0,column);
    const int first=volume_page_*volumes_per_page,last=qMin(volume_count,first+volumes_per_page);
    for(int index=first;index<last;++index){
        const auto volume=visible_volumes[index].toObject();const auto root=volume.value("root").toString();
        const auto capacity=volume.value("capacity").toInteger(),free=volume.value("free").toInteger();
        if(capacity<=0||free<0||free>capacity)continue;
        const int row=index-first+1;
        auto* name=plain_label(drive_name(volume),"storageVolumeName");name->setToolTip(name->text());table->addWidget(name,row,0);
        table->addWidget(plain_label(volume.value("filesystem").toString(),"storageSubtle"),row,1);
        auto* progress=new QProgressBar;progress->setObjectName("homeCapacityBar");progress->setRange(0,1000);
        progress->setValue(qRound(1000.0*static_cast<double>(capacity-free)/static_cast<double>(capacity)));progress->setTextVisible(false);progress->setFixedHeight(7);
        progress->setToolTip(QString::number(100.0*static_cast<double>(capacity-free)/static_cast<double>(capacity),'f',1)+"% used");table->addWidget(progress,row,2);
        table->addWidget(plain_label(bytes_text(capacity-free)),row,3);
        table->addWidget(plain_label(bytes_text(free)),row,4);
        const auto result=scan_result_.value("volumes").toObject().value(root).toObject();
        const bool known=valid_types(result.value("types").toArray());
        auto* status=plain_label(!known?"—":result.value("complete").toBool()?"Scanned":"Partial","storageScanState");
        status->setToolTip(!known?"Not scanned":result.value("complete").toBool()?"Approved folders scanned":"Partial scan of approved folders");
        status->setProperty("scanned",known);table->addWidget(status,row,5);
    }
    if(visible_volumes.isEmpty())table->addWidget(plain_label("No accessible volumes","storageSubtle"),1,0,1,6);
    volume_layout->addLayout(table);
    if(!all&&scanned){
        auto* large_button=new QPushButton("Large Files");large_button->setObjectName("homeLargeFiles");
        connect(large_button,&QPushButton::clicked,this,[this]{QTimer::singleShot(0,this,[this]{show_large_files();});});
        volume_header->insertWidget(1,large_button);
    }
    devices_layout_->addWidget(volume_panel,0);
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
        page.findChild<QPushButton*>("homeOpenLibrary")||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=5)return false;
    auto* next=page.findChild<QPushButton*>("storageNext");
    if(!next||!next->isEnabled())return false;
    next->click();QCoreApplication::processEvents();
    if(page.volume_page_!=1||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=3)return false;
    page.select_volume("E:/");
    if(page.heading_->text()!="Fixture (E:)"||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=1)return false;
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
    if(!chart)return false;
    chart->resize(200,160);if(chart->grab().isNull())return false;
    page.resize(790,490);page.layout()->activate();page.show();QCoreApplication::processEvents();
    auto* content=page.findChild<QWidget*>("homeStorageContent");
    if(!content||content->geometry().bottom()>page.height()||page.height()>490)return false;
    page.clear_scan_results();return page.scan_result_.isEmpty()&&page.last_scan_time_.isEmpty();
}
