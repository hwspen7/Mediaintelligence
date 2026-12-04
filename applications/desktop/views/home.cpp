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
    content_layout=new QVBoxLayout(card);content_layout->setContentsMargins(13,11,13,11);content_layout->setSpacing(8);
    return card;
}
void section_heading(QVBoxLayout* content_layout,const QString& title,DesktopGlyph icon){
    auto* line=new QHBoxLayout;line->setSpacing(8);
    auto* glyph=new QLabel;glyph->setPixmap(desktop_icon(icon,QColor("#771719")).pixmap(21,21));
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
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(18,14,18,12);layout->setSpacing(10);
    auto* top=new QHBoxLayout;
    heading_=plain_label("All Storage","pageTitle");top->addWidget(heading_);top->addStretch();
    refresh_=new QPushButton("Refresh");refresh_->setObjectName("homeRefresh");
    scan_=new QPushButton("Quick Scan");scan_->setObjectName("homeQuickScan");scan_->setProperty("role","primary");
    scan_->setIcon(desktop_icon(DesktopGlyph::Scan,Qt::white));
    cancel_=new QPushButton("Cancel");cancel_->setObjectName("homeCancelScan");cancel_->hide();
    auto* access=new QPushButton("Access");access->setObjectName("homePrivacy");
    top->addWidget(refresh_);top->addWidget(access);top->addWidget(scan_);top->addWidget(cancel_);layout->addLayout(top);
    summary_=plain_label("Storage information not loaded","homeSummary");layout->addWidget(summary_);
    auto* scroll=new QScrollArea;scroll->setObjectName("homeStorageScroll");scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
    auto* content=new QWidget;content->setObjectName("homeStorageContent");
    devices_layout_=new QVBoxLayout(content);devices_layout_->setContentsMargins(0,0,4,0);devices_layout_->setSpacing(8);
    scroll->setWidget(content);layout->addWidget(scroll,1);
    scan_status_=plain_label("Media usage not scanned","homeScanStatus");scan_status_->setWordWrap(true);layout->addWidget(scan_status_);
    connect(refresh_,&QPushButton::clicked,this,[this]{refresh();});
    connect(scan_,&QPushButton::clicked,this,[this]{scan();});
    connect(access,&QPushButton::clicked,this,[this]{if(open_access_)open_access_();else configure();});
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
        if(scan_generation_.isEmpty()||(!busy()&&scan_result_.isEmpty()&&scan_history_.isEmpty()))return;
        if(!quick_scan_authority::active(scan_generation_)){
            const bool stopped=stop_scan();
            clear_scan_results();approved_.clear();scan_generation_.clear();scan_run_.clear();render();
            scan_status_->setText(stopped?"Scan access revoked":"Stopping scan; termination not confirmed");
        }
    });
    access_monitor_.start();
    device_monitor_.setInterval(10000);
    connect(&device_monitor_,&QTimer::timeout,this,[this]{if(isVisible()&&!busy())launch("storage",{"--storage-overview"});});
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
    device_monitor_.start();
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
    approved_.clear();scan_generation_.clear();scan_run_.clear();clear_scan_results();output_.clear();
    render();
    scan_status_->setText(!cleared?"Could not persist access revocation":!stopped?"Stopping scan; termination not confirmed":"Media usage not scanned");
}
void HomePage::scan(){
    if(busy())return;
    if(approved_.isEmpty()){configure();if(approved_.isEmpty())return;}
    // Clicking Quick Scan authorizes one execution within the existing grant.
    // Always verify current directory identity; never scan automatically.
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
        if(!scan_history_.isEmpty()){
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
        if(prior_devices!=devices_||results_invalidated||prior_selection!=selected_volume_||summary_->text()=="Reading storage information...")render();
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
        if(report.value("complete").toBool()){
            qint64 observed=0;
            for(const auto& record:report.value("types").toArray())observed+=record.toObject().value("files").toInteger();
            scan_history_.append(QJsonObject{{"time",last_scan_time_},{"files",observed}});
            while(scan_history_.size()>7)scan_history_.removeAt(0);
        }
        render();
        const auto state=report.value("complete").toBool()?QString("Scan completed"):QString("Partial scan");
        scan_status_->setText(state+"  |  "+QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm")+
            "  |  "+count_text(report.value("skipped").toInteger())+" excluded, "+count_text(report.value("errors").toInteger())+" unavailable");
    }
}
void HomePage::clear_scan_results(){
    scan_result_={};scan_history_={};last_scan_time_.clear();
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
    selected_volume_=root;render();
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
    summary_->setText(devices_.isEmpty()?"No accessible local volumes":
        all?QString::number(devices_.size())+" accessible drives  |  "+QString::number(counted.size())+" identified volumes":
        visible_volumes.isEmpty()?QString("Volume unavailable"):visible_volumes.first().toObject().value("filesystem").toString());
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
    const QString missing="Not scanned";
    const auto used=capacity_sum-free_sum;
    QVBoxLayout* metric_layout{};
    auto* metrics=dashboard_card("storageMetrics",metric_layout);
    auto* metric_row=new QHBoxLayout;metric_row->setSpacing(12);
    auto* illustration=new QLabel;illustration->setPixmap(desktop_icon(DesktopGlyph::Archive,QColor("#771719"),QColor("#f5e6e6")).pixmap(58,58));
    illustration->setAccessibleName("Storage");metric_row->addWidget(illustration,0,Qt::AlignVCenter);
    const auto metric=[&](const QString& title,const QString& value,const QString& detail,DesktopGlyph symbol){
        auto* column=new QVBoxLayout;column->setSpacing(4);
        auto* line=new QHBoxLayout;line->setSpacing(6);
        auto* glyph=new QLabel;glyph->setPixmap(desktop_icon(symbol,QColor("#771719")).pixmap(21,21));line->addWidget(glyph);
        line->addWidget(plain_label(title,"storageMetricLabel"),1);column->addLayout(line);
        auto* number=plain_label(value,"storageValue");number->setWordWrap(true);column->addWidget(number);
        auto* sub=plain_label(detail,"storageSubtle");sub->setWordWrap(true);column->addWidget(sub);
        metric_row->addLayout(column,1);
    };
    metric("Total storage",capacity_sum?bytes_text(capacity_sum):"Unavailable",all?"Identified volumes":"Selected volume",DesktopGlyph::Archive);
    metric("Used",capacity_sum?bytes_text(used):"Unavailable",capacity_sum?QString::number(100.0*static_cast<double>(used)/static_cast<double>(capacity_sum),'f',1)+"% used":QString(),DesktopGlyph::Files);
    metric("Free",capacity_sum?bytes_text(free_sum):"Unavailable",capacity_sum?QString::number(100.0*static_cast<double>(free_sum)/static_cast<double>(capacity_sum),'f',1)+"% free":QString(),DesktopGlyph::Archive);
    metric("Media scanned",scanned?count_text(file_count):missing,scanned?size_text+"  |  "+(complete?"Complete":"Partial"):"Approved folders only",DesktopGlyph::Image);
    metric("Potential savings",!all?"See All Storage":review_candidate_bytes_>=0?bytes_text(review_candidate_bytes_):exact_groups_>=0?"Not estimated":"Review required",
        all&&review_candidate_bytes_>=0?"Library review · logical estimate":"Exact duplicate review",DesktopGlyph::Duplicate);
    metric_layout->addLayout(metric_row);devices_layout_->addWidget(metrics);
    auto* top_row=new QHBoxLayout;top_row->setSpacing(10);
    QVBoxLayout* distribution_layout{};
    auto* distribution=dashboard_card("storagePanel",distribution_layout);
    section_heading(distribution_layout,"Media distribution",DesktopGlyph::Image);
    auto* dist_content=new QHBoxLayout;dist_content->setSpacing(8);
    dist_content->addWidget(new storage_charts::Distribution(category_sizes,scanned?size_text:"—",scanned?"Scanned media":"Not scanned",scanned),1);
    auto* legend=new QVBoxLayout;legend->setSpacing(9);legend->addStretch();
    const QStringList category_names{"Images","Videos","Audio"};
    for(int i=0;i<3;++i){
        auto* row=new QHBoxLayout;row->setSpacing(6);
        auto* swatch=new QFrame;swatch->setFixedSize(9,9);swatch->setStyleSheet("background:"+storage_charts::media_category_colors[static_cast<std::size_t>(i)].name()+";border-radius:4px;");
        row->addWidget(swatch);row->addWidget(plain_label(category_names[i]),1);
        const auto value=scanned?bytes_text(types[i].toObject().value("bytes").toInteger())+
            (distribution_total>0?"  "+QString::number(100.0*category_sizes[static_cast<std::size_t>(i)]/distribution_total,'f',1)+"%":QString()):QString("—");
        row->addWidget(plain_label(value,"storageLegendValue"));legend->addLayout(row);
    }
    legend->addStretch();dist_content->addLayout(legend,1);distribution_layout->addLayout(dist_content,1);
    top_row->addWidget(distribution,4);
    QVBoxLayout* insight_layout{};
    auto* insights=dashboard_card("storagePanel",insight_layout);
    section_heading(insight_layout,"Media insights",DesktopGlyph::Review);
    auto* insight_form=new QFormLayout;insight_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);insight_form->setVerticalSpacing(10);
    const auto insight=[&](const QString& name,const QString& value){auto* field=plain_label(value,"storageInsightValue");field->setWordWrap(true);insight_form->addRow(plain_label(name),field);};
    const auto largest=std::max_element(category_sizes.begin(),category_sizes.end())-category_sizes.begin();
    insight("Top category",scanned&&distribution_total>0?category_names[static_cast<int>(largest)]:scanned?"No media":missing);
    insight("Exact groups",all&&exact_groups_>=0?count_text(exact_groups_)+" (library review)":all?"Review required":"See All Storage");
    if(all&&review_candidates_>=0)insight("Duplicate candidates",count_text(review_candidates_));
    insight("Large files (≥ 1 GiB)",scanned?count_text(observed.value("large_files").toInteger())+"  |  "+bytes_text(observed.value("large_bytes").toInteger()):missing);
    insight("Last scan",scanned?last_scan_time_:missing);
    insight("Scope",scanned?(complete?"Approved folders":"Partial results"):"Approved folders only");
    insight_layout->addLayout(insight_form);insight_layout->addStretch();top_row->addWidget(insights,4);
    QVBoxLayout* action_layout{};
    auto* actions=dashboard_card("storagePanel",action_layout);
    section_heading(action_layout,"Quick actions",DesktopGlyph::Scan);
    auto* buttons=new QGridLayout;buttons->setSpacing(7);
    const auto action=[&](const QString& name,const QString& key,DesktopGlyph symbol,int row,int column,std::function<void()> handler){
        auto* button=new QPushButton(name);button->setObjectName(key);button->setProperty("storageAction",true);
        button->setIcon(desktop_icon(symbol,QColor("#771719")));button->setMinimumHeight(46);
        button->setCursor(Qt::PointingHandCursor);button->setEnabled(static_cast<bool>(handler));
        connect(button,&QPushButton::clicked,this,[this,handler]{if(handler)QTimer::singleShot(0,this,handler);});buttons->addWidget(button,row,column);
    };
    action("Open Library","homeOpenLibrary",DesktopGlyph::Folder,0,0,open_library_);
    action("View Duplicates","homeOpenReview",DesktopGlyph::Duplicate,0,1,open_review_);
    action("Large Files","homeLargeFiles",DesktopGlyph::Files,1,0,[this]{show_large_files();});
    action("Manage Access","homeManageAccess",DesktopGlyph::Settings,1,1,open_access_);
    action_layout->addLayout(buttons);action_layout->addStretch();top_row->addWidget(actions,3);
    devices_layout_->addLayout(top_row);
    auto* lower=new QHBoxLayout;lower->setSpacing(10);
    QVBoxLayout* volume_layout{};
    auto* volume_panel=dashboard_card("storagePanel",volume_layout);
    section_heading(volume_layout,all?"Volume overview":"Volume details",DesktopGlyph::Archive);
    for(const auto& item:visible_volumes){
        const auto volume=item.toObject();const auto root=volume.value("root").toString();
        const auto capacity=volume.value("capacity").toInteger(),free=volume.value("free").toInteger();
        if(capacity<=0||free<0||free>capacity)continue;
        auto* line=new QHBoxLayout;line->setSpacing(8);
        auto* name=plain_label(drive_name(volume),"storageVolumeName");name->setWordWrap(true);line->addWidget(name,3);
        auto* usage=new QVBoxLayout;usage->setSpacing(3);
        auto* progress=new QProgressBar;progress->setObjectName("homeCapacityBar");progress->setRange(0,1000);
        progress->setValue(qRound(1000.0*static_cast<double>(capacity-free)/static_cast<double>(capacity)));progress->setTextVisible(false);progress->setFixedHeight(8);
        usage->addWidget(progress);usage->addWidget(plain_label(bytes_text(capacity-free)+" used","storageSubtle"));line->addLayout(usage,4);
        auto* space=plain_label(bytes_text(free)+" free of "+bytes_text(capacity),"storageSubtle");space->setWordWrap(true);line->addWidget(space,3);
        auto* fs=plain_label(volume.value("filesystem").toString(),"storageFilesystem");fs->setAlignment(Qt::AlignCenter);line->addWidget(fs);
        volume_layout->addLayout(line);
        const auto result=scan_result_.value("volumes").toObject().value(root).toObject();
        auto* scan_label=plain_label(!valid_types(result.value("types").toArray())?"Not scanned":(result.value("complete").toBool()?"Approved folders: ":"Partial: ")+
            bytes_text(result.value("types").toArray()[0].toObject().value("bytes").toInteger())+" images  |  "+
            bytes_text(result.value("types").toArray()[1].toObject().value("bytes").toInteger())+" videos  |  "+
            bytes_text(result.value("types").toArray()[2].toObject().value("bytes").toInteger())+" audio","storageSubtle");
        scan_label->setWordWrap(true);volume_layout->addWidget(scan_label);
        auto* separator=new QFrame;separator->setObjectName("storageDivider");separator->setFixedHeight(1);volume_layout->addWidget(separator);
    }
    if(visible_volumes.isEmpty())volume_layout->addWidget(plain_label("No accessible volumes","storageSubtle"));
    volume_layout->addStretch();lower->addWidget(volume_panel,6);
    QVBoxLayout* activity_layout{};
    auto* activity=dashboard_card("storagePanel",activity_layout);
    section_heading(activity_layout,all?"Scan activity":"Media files by type",DesktopGlyph::Review);
    if(all){
        activity_layout->addWidget(new storage_charts::Activity(scan_history_),1);
        activity_layout->addWidget(plain_label("Completed scans · this session","storageSubtle"));
    }else{
        for(int i=0;i<3;++i){
            auto* line=new QHBoxLayout;line->addWidget(plain_label(category_names[i]),1);
            line->addWidget(plain_label(scanned?count_text(types[i].toObject().value("files").toInteger()):missing));activity_layout->addLayout(line);
        }
        activity_layout->addStretch();
    }
    lower->addWidget(activity,4);devices_layout_->addLayout(lower);devices_layout_->addStretch();
}
bool HomePage::storage_dashboard_self_test(){
    HomePage page;
    page.devices_=QJsonArray{
        QJsonObject{{"root","C:/"},{"label","Fixture"},{"capacity",1000},{"free",250},{"volume_id","fixture-a"},{"filesystem","NTFS"}},
        QJsonObject{{"root","E:/"},{"label","Second"},{"capacity",2000},{"free",1500},{"volume_id","fixture-b"},{"filesystem","exFAT"}}};
    page.render();
    if(page.heading_->text()!="All Storage"||!page.findChild<QWidget*>("storageDistributionChart")||
        !page.findChild<QWidget*>("storageActivityChart")||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=2)return false;
    page.select_volume("E:/");
    if(page.heading_->text()!="Second (E:)"||page.findChildren<QProgressBar*>("homeCapacityBar").size()!=1)return false;
    page.select_volume("X:/");if(page.selected_volume_!="E:/")return false;
    page.select_volume({});if(page.heading_->text()!="All Storage"||page.findChildren<QWidget*>("storageDistributionChart").size()!=1||
        page.findChildren<QPushButton*>("homeOpenLibrary").size()!=1)return false;
    page.set_review_summary(2,3,1234);
    if(page.review_candidate_bytes_!=1234||page.findChildren<QWidget*>("storageActivityChart").size()!=1)return false;
    page.scan_result_=QJsonObject{{"complete",true},{"large_files",1},{"large_bytes",1073741824},
        {"types",QJsonArray{QJsonObject{{"files",2},{"bytes",100}},QJsonObject{{"files",1},{"bytes",1073741824}},QJsonObject{{"files",4},{"bytes",200}}}}};
    page.last_scan_time_="2026-01-01 12:00";
    page.scan_history_.append(QJsonObject{{"files",7},{"time","2026-01-01 12:00"}});
    page.render();
    auto* distribution_chart=page.findChild<QWidget*>("storageDistributionChart");
    auto* activity_chart=page.findChild<QWidget*>("storageActivityChart");
    if(!distribution_chart||!activity_chart)return false;
    distribution_chart->resize(200,200);activity_chart->resize(320,160);
    if(distribution_chart->grab().isNull()||activity_chart->grab().isNull())return false;
    page.clear_scan_results();return page.scan_history_.isEmpty()&&page.scan_result_.isEmpty();
}
