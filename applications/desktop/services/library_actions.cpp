#include "../shell/main_window.hpp"
#include <stdexcept>
#include "../analysis_review.hpp"
#include <QStandardPaths>
#include <QSettings>

void Window::bind_library_actions(){
        connect(required_control("openReview"),&QPushButton::clicked,this,[this]{
            if(library_->text().trimmed().isEmpty())return;
            const auto selected=QFileDialog::getOpenFileName(this,"Open completed review",{},"SQLite (*.sqlite)");
            if(selected.isEmpty())return;
            database_=selected;review_root_=path(library_);page_offset_=0;load_groups();
        });
        connect(required_control("comparePreviews"),&QPushButton::clicked,this,[this]{
            const auto* item=groups_->currentItem();if(!item)return;
            const auto src=item->data(0,Qt::UserRole).toString(),keep=item->data(1,Qt::UserRole).toString();
            const auto sha=item->data(2,Qt::UserRole).toString(),keep_sha=item->data(3,Qt::UserRole).toString();
            preview_one(src,sha,[this,keep,keep_sha](QImage first){
                preview_one(keep,keep_sha,[this,first=std::move(first)](QImage second){show_pair(first,second);});
            });
        });
        connect(required_control("selectedQuality"),&QPushButton::clicked,this,[this]{
            const auto* item=groups_->currentItem();if(!item)return;
            inspect_native_report(item->data(0,Qt::UserRole).toString(),item->data(2,Qt::UserRole).toString());
        });
        connect(required_control("keeperRecommendations"),&QPushButton::clicked,this,[this]{
            if(database_.isEmpty()||!review_runtime())return;
            const auto out=QFileDialog::getSaveFileName(this,"New quality report",{},"JSON (*.json)");
            if(out.isEmpty()||QFileInfo::exists(out))return;
            start(path(python_),{QDir(path(repo_)).filePath("intelligence/perceptual_quality/quality_keeper_review.py"),"--database",database_,
                "--workspace",path(workspace_),"--cli",exe("media_cli"),"--image-worker",exe("media_bmp_worker"),
                "--video-worker",exe("media_video_worker"),"--output",out},[this,out](const QByteArray& b){
                    append("Recommendation-only report: "+out+" "+QString::fromUtf8(b));
                });
        });
}


void Window::configure_default_runtime(){
    const QDir application(QCoreApplication::applicationDirPath());
    if(bin_->text().trimmed().isEmpty())bin_->setText(application.absolutePath());
    if(python_->text().trimmed().isEmpty())python_->setText(semantic_runtime());
    if(repo_->text().trimmed().isEmpty()){
        const auto script=semantic_script();
        if(!script.isEmpty()){
            QDir root(QFileInfo(script).absolutePath());
            if(root.cdUp()&&root.cdUp())repo_->setText(root.absolutePath());
        }
    }
    if(model_->text().trimmed().isEmpty()&&sha_->text().trimmed().isEmpty()){
        const auto model=application.filePath("models/similarity/mobilenet_v3_large.onnx");
        QFile receipt(application.filePath("models/similarity/manifest.json"));
        if(QFileInfo(model).isFile()&&receipt.open(QIODevice::ReadOnly)&&receipt.size()<=65536){
            const auto record=json(receipt.readAll());
            const auto sha=record.value("sha256").toString();
            const auto dimensions=record.value("dimensions").toInt();
            if(record.value("schema").toInt()==1&&record.value("native_verified").toBool()&&
                record.value("model").toString()=="mobilenet_v3_large.onnx"&&dimensions==960&&analysis_review::digest(sha)){
                model_->setText(model);sha_->setText(sha);model_dimensions_->setCurrentText("960");
            }
        }
    }
    update_semantic_settings();
}

QString Window::scan_root()const{
    return scan_active_?scan_source_:QFileInfo(path(library_)).canonicalFilePath();
}
void Window::build_scan(){
    auto* column=create_page(QString(),"scanPage",DesktopGlyph::Scan);
    scan_title_=new QLabel;scan_title_->setObjectName("folderTitle");scan_title_->setStyleSheet("font-size:20px;font-weight:600;");
    column->addWidget(scan_title_);
    auto* configuration=new QFrame;configuration->setObjectName("settingsGroup");auto* form=new QFormLayout(configuration);
    form->setContentsMargins(14,10,14,10);form->setSpacing(8);
    scan_path_=new QLabel;scan_path_->setTextFormat(Qt::PlainText);scan_path_->setWordWrap(true);
    scan_path_->setObjectName("scanSourcePath");form->addRow("Path",scan_path_);
    scan_mode_=new QComboBox;scan_mode_->setObjectName("scanSearchMode");scan_mode_->addItems({"Standard","Advanced"});
    form->addRow("Mode",scan_mode_);
    auto* scope=new QLabel("Includes subfolders");scope->setObjectName("scanScope");form->addRow("Scope",scope);
    column->addWidget(configuration);
    auto* actions=new QHBoxLayout;scan_start_=new QPushButton("Start scan");scan_start_->setObjectName("scanStart");mark_primary(scan_start_);actions->addWidget(scan_start_);
    scan_results_=new QPushButton("View results");scan_results_->setObjectName("scanViewResults");actions->addWidget(scan_results_);actions->addStretch();
    column->addLayout(actions);
    scan_status_=new QLabel("No scan yet");scan_status_->setObjectName("scanStatus");scan_status_->setTextFormat(Qt::PlainText);column->addWidget(scan_status_);
    scan_progress_=new QProgressBar;scan_progress_->setObjectName("scanProgress");scan_progress_->setRange(0,0);scan_progress_->hide();column->addWidget(scan_progress_);
    scan_evidence_=new QTreeWidget;scan_evidence_->setObjectName("scanEvidence");scan_evidence_->setHeaderLabels({"Property","Value"});
    scan_evidence_->setEditTriggers(QAbstractItemView::NoEditTriggers);scan_evidence_->setUniformRowHeights(true);
    scan_evidence_->header()->setSectionResizeMode(0,QHeaderView::ResizeToContents);scan_evidence_->header()->setSectionResizeMode(1,QHeaderView::Stretch);
    column->addWidget(scan_evidence_,1);
    connect(scan_start_,&QPushButton::clicked,this,[this]{begin_scan();});
    connect(scan_results_,&QPushButton::clicked,this,[this]{
        if(scan_active_||scan_database_.isEmpty())return;
        if(scan_kind_==1){database_=scan_database_;review_root_=scan_result_source_;page_offset_=0;load_groups();pages_->setCurrentIndex(1);}
        else if(scan_kind_==3)show_semantic_classification(scan_database_);
    });
    select_scan_kind(0);
}
void Window::update_scan_path(){
    if(!library_view_)return;
    const auto current=library_view_->current_directory();
    if(current.isEmpty())use_current_path_=false;
    auto* sidebar=findChild<QListWidget*>("folderNavigation");
    auto* scopeWidget=sidebar&&sidebar->count()>0?sidebar->itemWidget(sidebar->item(sidebar->count()-1)):nullptr;
    if(auto* label=scopeWidget?scopeWidget->findChild<QLabel*>("libraryScopePath"):nullptr){
        label->setText(label->fontMetrics().elidedText(QDir::toNativeSeparators(current),Qt::ElideMiddle,170));label->setToolTip(current);
    }
    if(auto* toggle=scopeWidget?scopeWidget->findChild<QPushButton*>("libraryUseCurrentPath"):nullptr){
        const QSignalBlocker block(toggle);toggle->setChecked(use_current_path_);toggle->setEnabled(!current.isEmpty());
        QPixmap mark(32,18);mark.fill(Qt::transparent);QPainter painter(&mark);painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);painter.setBrush(use_current_path_?QColor("#771719"):QColor("#c9c3c3"));painter.drawRoundedRect(QRectF(1,2,30,14),7,7);
        painter.setBrush(Qt::white);painter.drawEllipse(QRectF(use_current_path_?17:3,3,12,12));painter.end();toggle->setIcon(QIcon(mark));
    }
    if(scan_path_){
        const auto source=scan_active_?scan_source_:current;
        scan_path_->setText(source.isEmpty()?QString("No Library path selected"):QDir::toNativeSeparators(source));
        scan_path_->setToolTip(source);
    }
    refresh_scan_controls();
}
void Window::refresh_scan_controls(){
    if(!scan_start_)return;
    scan_start_->setEnabled(!scan_active_&&process_.state()==QProcess::NotRunning&&use_current_path_&&library_view_&&!library_view_->current_directory().isEmpty());
    scan_mode_->setEnabled(!scan_active_&&scan_kind_==1);
    scan_results_->setEnabled(!scan_active_&&!scan_database_.isEmpty()&&(scan_kind_==1||scan_kind_==3));
}
void Window::select_scan_kind(int kind){
    if(kind<0||kind>=4)return;
    if(scan_active_){
        if(auto* sidebar=findChild<QListWidget*>("folderNavigation")){const QSignalBlocker blocker(sidebar);sidebar->setCurrentRow(scan_kind_);}
        return;
    }
    static const QStringList names{"Exact Duplicates","Similar Media","Media Inventory","Semantic Classification"};
    if(scan_kind_!=kind){scan_database_.clear();scan_result_source_.clear();scan_evidence_->clear();scan_status_->setText("No scan yet");}
    scan_kind_=kind;scan_title_->setText(names[kind]);
    scan_mode_->setVisible(kind==1);
    if(auto* form=qobject_cast<QFormLayout*>(scan_mode_->parentWidget()->layout()))if(auto* label=form->labelForField(scan_mode_))label->setVisible(kind==1);
    refresh_scan_controls();
}
void Window::begin_scan(){
    if(scan_active_||process_.state()!=QProcess::NotRunning||!use_current_path_||!library_view_)return;
    const auto current=library_view_->current_directory();
    if(current.isEmpty()||!QFileInfo(current).isDir())return;
    scan_source_=current;scan_result_source_=current;scan_database_.clear();scan_evidence_->clear();
    scan_active_=true;scan_status_->setText("Preparing");scan_progress_->show();
    if(auto* ribbon=findChild<QFrame*>("commandRibbon")){
        for(auto* button:ribbon->findChildren<QToolButton*>()){
            const auto name=button->objectName();
            if(!name.startsWith("command")||name=="commandHome"||name=="commandLibrary"||name=="commandScan"||!button->isEnabled())continue;
            scan_disabled_commands_.append(button);button->setEnabled(false);
        }
    }
    update_scan_path();
    const auto mode=scan_mode_->currentIndex();
    ensure_scan_environment([this,mode]{
        switch(scan_kind_){
        case 0:inspect_exact_duplicates();break;
        case 1:scan_library(mode==1);break;
        case 2:inspect_read_only_inventory();break;
        case 3:prepare_semantic_model([this]{run_semantic_classification();});break;
        }
    });
    if(process_.state()==QProcess::NotRunning&&!scan_worker_&&scan_active_)finish_scan("Scan not started");
}
void Window::finish_scan(const QString& status){
    scan_active_=false;
    for(const auto& button:scan_disabled_commands_)if(button)button->setEnabled(true);
    scan_disabled_commands_.clear();
    if(scan_progress_)scan_progress_->hide();
    if(scan_status_)scan_status_->setText(status);
    update_overview_detail();
    update_scan_path();
}
void Window::show_scan_evidence(const QJsonObject& result){
    scan_evidence_->clear();int budget=1200;
    for(auto it=result.begin();it!=result.end()&&budget>0;++it)analysis_review::append(scan_evidence_->invisibleRootItem(),it.key(),it.value(),budget);
    scan_evidence_->expandToDepth(0);
    finish_scan("Completed");
}
void Window::validate_scan_report(std::function<QJsonObject()> validate){
    auto result=std::make_shared<QJsonObject>();
    auto error=std::make_shared<QString>();
    scan_status_->setText("Verifying evidence");
    auto* worker=QThread::create([validate=std::move(validate),result,error]{
        try{*result=validate();}catch(const std::exception& exc){*error=QString::fromUtf8(exc.what());}
        catch(...){*error="Evidence verification failed";}
    });
    scan_worker_=worker;
    connect(worker,&QThread::finished,this,[this,worker,result,error]{
        scan_worker_=nullptr;worker->deleteLater();
        if(!error->isEmpty()||result->isEmpty()){append(*error);finish_scan("Evidence verification failed");return;}
        show_scan_evidence(*result);
    });
    worker->start();
}

void Window::ensure_scan_environment(std::function<void()> continuation){
    if(process_.state()!=QProcess::NotRunning)return;
    configure_default_runtime();
    if(scan_root().isEmpty()||!QFileInfo(scan_root()).isDir())return;
    if(!QFileInfo(exe("media_cli")).isFile()){
        QMessageBox::warning(this,"Scan","The native engine is missing from the application package.");return;
    }
    const auto library=scan_root();
    if(library.isEmpty()){QMessageBox::warning(this,"Scan","Library unavailable.");return;}
    if(workspace_->text().trimmed().isEmpty()){
        const auto parent=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        if(parent.isEmpty()||!QDir().mkpath(parent)){
            QMessageBox::warning(this,"Scan","Private application storage is unavailable.");return;
        }
        workspace_->setText(QDir(parent).filePath("MediaIntelligence-Workspace"));
    }
    const auto target=QFileInfo(path(workspace_)).absoluteFilePath();
    if(LibraryView::within_root(library,target)||LibraryView::within_root(target,library)||library.compare(target,Qt::CaseInsensitive)==0){
        QMessageBox::warning(this,"Scan","The private workspace must be outside the selected media library.");return;
    }
    const auto validate=[this,target,continuation]{
        start(exe("media_cli"),{"workspace-settings",target},[this,continuation](const QByteArray& raw){
            if(!QRegularExpression("^Generation: [0-9]+\\r?\\nWorkers: [0-9]+\\r?\\nGlobal I/O: [0-9]+\\r?\\nPer-volume I/O: [0-9]+\\r?\\nDatabase pages: [0-9]+\\s*$").match(QString::fromUtf8(raw)).hasMatch()){
                QMessageBox::warning(this,"Scan","Private workspace validation failed.");return;
            }
            continuation();
        },[this](const QString& error){QMessageBox::warning(this,"Scan",error);});
    };
    if(!QFileInfo::exists(target)){
        start(exe("media_cli"),{"workspace-init",target},[validate](const QByteArray&){validate();},
            [this](const QString& error){QMessageBox::warning(this,"Scan",error);});
        return;
    }
    if(!QFileInfo(target).isDir()||QFileInfo(target).isSymLink()){
        QMessageBox::warning(this,"Scan","Invalid private workspace.");return;
    }
    validate();
}

void Window::inspect_read_only_inventory(){
    if(process_.state()!=QProcess::NotRunning)return;
    const auto root=scan_root();
    const auto workspace=QFileInfo(path(workspace_)).canonicalFilePath();
    if(root.isEmpty()||workspace_->text().trimmed().isEmpty()||
        root.isEmpty()||workspace.isEmpty()||!QFileInfo(root).isDir()||!QFileInfo(workspace).isDir()){
        QMessageBox::warning(this,"Read-only inventory","Configure the library and an evidence workspace.");return;
    }
    // Do not create inventory reports inside the source library.
    if(LibraryView::within_root(root,workspace)||root.compare(workspace,Qt::CaseInsensitive)==0){
        QMessageBox::warning(this,"Read-only inventory","Select an evidence workspace outside the source library.");return;
    }
    const auto out=QDir(workspace).filePath("inventory-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".jsonl");
    const auto partial=out+".partial";
    {
        QFile reservation(partial);
        if(!reservation.open(QIODevice::WriteOnly|QIODevice::NewOnly)){append("Inventory evidence reservation failed");return;}
    }
    start(exe("media_cli"),{"review-inventory-jsonl",root},[this,root,out,partial](const QByteArray&){
        validate_scan_report([root,out,partial]()->QJsonObject{
        QFile input(partial);
        if(!input.open(QIODevice::ReadOnly)){throw std::runtime_error("Inventory evidence unavailable");}
        qint64 count=0,images=0,videos=0,audio=0;
        QJsonObject footer;bool ended=false;
        while(!input.atEnd()){
            const auto line=input.readLine(256*1024+1);
            if(line.isEmpty()||!line.endsWith('\n')||line.size()>256*1024){throw std::runtime_error("Incomplete inventory record");}
            const auto row=Window::json(line);
            if(ended||row.isEmpty()||!row.value("review_only").toBool()||
                row.value("mutation_authorized").toBool(true)){throw std::runtime_error("Invalid inventory evidence");}
            const auto kind=row.value("kind").toString();
            if(kind=="footer"){
                if(!row.value("complete").toBool()||row.value("files").toInteger(-1)!=count){
                    throw std::runtime_error("Inventory coverage mismatch");
                }
                footer=row;ended=true;continue;
            }
            const auto relative=row.value("path").toString();
            const auto clean=QDir::cleanPath(relative);
            const auto media=row.value("media").toString();
            if(kind!="file"||relative.isEmpty()||QDir::isAbsolutePath(relative)||clean=="."||clean==".."||
                clean.startsWith("../")||relative.contains('\\')||relative.contains(':')||
                row.contains("identity")||!analysis_review::digest(row.value("sha256").toString())||
                row.value("bytes").toInteger(-1)<0||(media!="image"&&media!="video"&&media!="audio")){
                throw std::runtime_error("Invalid read-only inventory file record");
            }
            ++count;
            if(media=="image")++images;else if(media=="video")++videos;else ++audio;
        }
        if(!ended){throw std::runtime_error("Inventory completion record missing");}
        input.close();
        if(!QFile::rename(partial,out)){throw std::runtime_error("Inventory evidence publication failed");}
        footer.insert("library",root);footer.insert("images",images);
        footer.insert("videos",videos);footer.insert("audio",audio);footer.insert("evidence_path",out);
        footer.insert("persistent_identity",false);
        return footer;
        });
    },{},partial);
}

void Window::inspect_exact_duplicates(){
    if(process_.state()!=QProcess::NotRunning||scan_root().isEmpty()||workspace_->text().trimmed().isEmpty())return;
    const auto root=scan_root();
    const auto workspace=QFileInfo(path(workspace_)).canonicalFilePath();
    if(root.isEmpty()||workspace.isEmpty()||!QFileInfo(root).isDir()||!QFileInfo(workspace).isDir()||
        LibraryView::within_root(root,workspace)){
        append("Separate source library and private workspace required");return;
    }
    const auto out=QDir(workspace).filePath("exact-duplicates-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".txt");
    const auto partial=out+".partial";
    {
        QFile reserve(partial);
        if(!reserve.open(QIODevice::WriteOnly|QIODevice::NewOnly)){append("Exact review evidence reservation failed");return;}
    }
    start(exe("media_cli"),{"duplicates-external",workspace,root},[this,root,out,partial](const QByteArray&){
        validate_scan_report([root,out,partial]()->QJsonObject{
        QFile file(partial);
        if(!file.open(QIODevice::ReadOnly)){throw std::runtime_error("Exact review evidence unavailable");}
        const auto groups_line=QString::fromUtf8(file.readLine(256)).trimmed();
        const auto members_line=QString::fromUtf8(file.readLine(256)).trimmed();
        const auto groups=QRegularExpression("^Verified groups: ([0-9]+)$").match(groups_line);
        const auto members=QRegularExpression("^Members: ([0-9]+)$").match(members_line);
        bool groups_ok=false,members_ok=false;
        const auto expected_groups=groups.captured(1).toLongLong(&groups_ok),expected_members=members.captured(1).toLongLong(&members_ok);
        if(!groups_ok||!members_ok){throw std::runtime_error("Invalid exact review counts");}
        qint64 count=0,group_count=0,group_members=0;QString prior;
        QJsonArray preview;
        while(!file.atEnd()){
            const auto line=file.readLine(256*1024+1);
            if(!line.endsWith('\n')||line.size()>256*1024||line.size()<68||line.mid(64,2)!="  "){
                throw std::runtime_error("Invalid exact duplicate record");
            }
            const auto sha=QString::fromLatin1(line.left(64));
            auto filename=QString::fromUtf8(line.mid(66));filename.chop(1);if(filename.endsWith('\r'))filename.chop(1);
            if(!analysis_review::digest(sha)||filename.isEmpty()||(!prior.isEmpty()&&sha<prior)){
                throw std::runtime_error("Invalid exact duplicate group");
            }
            if(sha!=prior){
                if(!prior.isEmpty()&&group_members<2){throw std::runtime_error("Incomplete exact duplicate group");}
                prior=sha;++group_count;group_members=0;
            }
            ++count;++group_members;
            if(preview.size()<200)preview.append(QJsonObject{{"sha256",sha},{"path",filename}});
        }
        if(count!=expected_members||group_count!=expected_groups||(group_count&&group_members<2)){
            throw std::runtime_error("Exact review coverage mismatch");
        }
        file.close();
        if(!QFile::rename(partial,out)){throw std::runtime_error("Unable to publish exact duplicate evidence");}
        return QJsonObject{{"library",root},{"groups",group_count},{"members",count},{"preview",preview},{"evidence_path",out},{"review_only",true},{"mutation_authorized",false}};
        });
    },{},partial);
}

void Window::scan_library(bool advanced){
    if(process_.state()!=QProcess::NotRunning)return;
    if(!(scan_active_?QFileInfo(path(python_)).isFile()&&QFileInfo(path(repo_)).isDir()&&QFileInfo(path(model_)).isFile()&&analysis_review::digest(sha_->text()):config())){QMessageBox::warning(this,"Similar Media","The verified default similarity model or inference runtime is missing. Check Model inference in Settings.");return;}
    QStringList options{"--mode","sparse"};
    if(advanced){
        bool ok=false;
        const auto mode=QInputDialog::getItem(this,"Library retrieval","Search mode",{"sparse","reference"},0,false,&ok);
        if(!ok)return;
        options={"--mode",mode};
        const auto secondary=QMessageBox::question(this,"Secondary model","Include a separately trusted secondary ONNX model?",
            QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel,QMessageBox::No);
        if(secondary==QMessageBox::Cancel)return;
        if(secondary==QMessageBox::Yes){
            const auto model=QFileDialog::getOpenFileName(this,"Secondary ONNX model",path(library_),"ONNX (*.onnx)");
            if(model.isEmpty())return;
            const auto digest=QInputDialog::getText(this,"Secondary model","Expected trusted SHA-256",QLineEdit::Normal,{},&ok);
            if(!ok||!analysis_review::digest(digest)){
                append("Secondary model digest mismatch");return;
            }
            const auto dimensions=QInputDialog::getItem(this,"Secondary model","Output dimensions",{"512","576","768","960"},1,false,&ok);
            if(!ok)return;
            options<< "--secondary"<<model<<"--secondary-sha256"<<digest<<"--secondary-dimensions"<<dimensions;
        }
        const auto precision=QMessageBox::question(this,"Trusted image precision","Include regional precision evidence for a trusted RGB image corpus?",
            QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel,QMessageBox::No);
        if(precision==QMessageBox::Cancel)return;
        if(precision==QMessageBox::Yes){
            options<<"--trusted-image-precision";
            const auto precision_mode=QInputDialog::getItem(this,"Precision retrieval","Candidate strategy",{"sparse","reference"},0,false,&ok);
            if(!ok)return;
            if(precision_mode=="sparse")options<<"--image-precision-sparse";
            const auto reuse=QMessageBox::question(this,"Precision index","Reuse a verified completed precision database?",
                QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel,QMessageBox::No);
            if(reuse==QMessageBox::Cancel)return;
            if(reuse==QMessageBox::Yes){
                const auto prior=QFileDialog::getOpenFileName(this,"Trusted prior precision database",{},"SQLite (*.sqlite)");
                if(prior.isEmpty())return;
                const auto digest=QInputDialog::getText(this,"Prior precision database","Expected SHA-256",QLineEdit::Normal,{},&ok);
                if(!ok||!analysis_review::digest(digest)){
                    append("Prior precision database identity mismatch");return;
                }
                options<<"--image-precision-prior"<<prior<<"--image-precision-prior-sha256"<<digest;
            }
        }
    }
    const auto out=QDir(path(workspace_)).filePath("review-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".sqlite");
    if(QFileInfo::exists(out))return;
    const auto script=QDir(path(repo_)).filePath("intelligence/library_intelligence/scale_library_review.py");
    if(!QFileInfo(script).isFile()){append("Library analysis module missing");return;}
    const auto source=scan_root();
    if(!scan_active_){groups_->clear();clear_dashboard();database_=out;review_root_=source;page_offset_=0;previous_->setEnabled(false);next_->setEnabled(false);refresh_overview_rows();}
    const QStringList args{script,"--cli",exe("media_cli"),"--review",exe("media_library_review"),
        "--image-worker",exe("media_bmp_worker"),"--video-worker",exe("media_video_worker"),
        "--workspace",path(workspace_),"--library",source,"--model",path(model_),
        "--model-sha256",sha_->text(),"--dimensions",model_dimensions_->currentText(),"--output",out};
    start(path(python_),args+options,[this,out,source](const QByteArray& b){
        auto result=json(b);
        if(result.value("complete").toBool()&&result.value("review_only").toBool()&&!result.value("mutation_authorized").toBool(true)&&QFileInfo(out).isFile()){
            if(scan_active_){scan_database_=out;scan_result_source_=source;result.insert("library",source);result.insert("database",out);show_scan_evidence(result);}
            else load_groups();
        }else append("Library report incomplete or invalid");
    });
}

void Window::refresh_native_index(bool rebuild){
    if(process_.state()!=QProcess::NotRunning||workspace_->text().trimmed().isEmpty()||library_->text().trimmed().isEmpty())return;
    QStringList args{rebuild?"workspace-rebuild":"workspace-index",path(workspace_),path(library_)};
    if(rebuild){
        if(QMessageBox::question(this,"Rebuild inventory","Create a separate native index without replacing the previous database?",
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        args<<QUuid::createUuid().toString(QUuid::Id128).toLower();
    }
    start(exe("media_cli"),args,[this](const QByteArray& raw){
        const auto result=QString::fromUtf8(raw);
        if(!result.startsWith("Index published: yes")||!result.contains("Generation: ")||!result.contains("Database: ")){
            append("Native index evidence invalid");return;
        }
        QMessageBox::information(this,"Native library index",result.trimmed());
    });
}


namespace {
QString semantic_cache(){
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
        .filePath("MediaIntelligence/Models/clip-vit-base-patch32");
}
QString read_semantic_receipt(const QString& root){
    QFile receipt(QDir(root).filePath("manifest.sha256"));
    if(!receipt.open(QIODevice::ReadOnly)||receipt.size()>128)return {};
    const auto sha=QString::fromLatin1(receipt.readAll()).trimmed();
    return analysis_review::digest(sha)?sha:QString{};
}
}
QString Window::semantic_bundle()const{
    return QDir(QCoreApplication::applicationDirPath()).filePath("models/semantic");
}
QString Window::semantic_runtime()const{
    const auto bundled=QDir(QCoreApplication::applicationDirPath()).filePath("runtime/python/python.exe");
    if(QFileInfo(bundled).isFile())return bundled;
    if(!python_->text().trimmed().isEmpty()&&QFileInfo(path(python_)).isFile())return path(python_);
    const auto detected=QStandardPaths::findExecutable("python.exe");
    return detected.contains("WindowsApps",Qt::CaseInsensitive)?QString{}:detected;
}
QString Window::semantic_script()const{
    const QString relative="intelligence/library_intelligence/semantic_classification.py";
    if(!repo_->text().trimmed().isEmpty()){
        const auto configured=QDir(path(repo_)).filePath(relative);
        if(QFileInfo(configured).isFile())return configured;
    }
    QDir directory(QCoreApplication::applicationDirPath());
    for(int level=0;level<6;++level){
        const auto file=directory.filePath(relative);
        if(QFileInfo(file).isFile())return file;
        if(!directory.cdUp())break;
    }
    return {};
}
QString Window::semantic_manifest()const{
    for(const auto& parent:{semantic_bundle(),QFileInfo(semantic_cache()).absolutePath()}){
        const auto file=QDir(parent).filePath("clip-vit-base-patch32/manifest.json");
        if(QFileInfo(file).isFile()&&!read_semantic_receipt(parent).isEmpty())return file;
    }
    return {};
}
QString Window::semantic_manifest_digest()const{
    const auto manifest=semantic_manifest();
    if(manifest.isEmpty())return {};
    QDir parent(QFileInfo(manifest).absolutePath());if(!parent.cdUp())return {};
    return read_semantic_receipt(parent.absolutePath());
}
QString Window::semantic_device()const{
    QSettings config(QSettings::IniFormat,QSettings::UserScope,"MediaIntelligence","Desktop");
    const auto value=config.value("semantic/device","Automatic").toString();
    return value=="CUDA"?"cuda":value=="CPU"?"cpu":"auto";
}
void Window::update_semantic_settings(){
    auto* status=findChild<QLabel*>("settingsSemanticStatus");
    auto* prepare=findChild<QPushButton*>("settingsSemanticPrepare");
    if(!status||!prepare)return;
    const bool installed=!semantic_manifest().isEmpty();
    const bool runtime=!semantic_runtime().isEmpty()&&!semantic_script().isEmpty();
    status->setText(!runtime?"Runtime unavailable":installed?"Installed · verify":"Not installed");
    prepare->setEnabled(runtime&&!installed);
}
void Window::verify_semantic_configuration(){
    if(process_.state()!=QProcess::NotRunning)return;
    const auto manifest=semantic_manifest(),runtime=semantic_runtime(),script=semantic_script(),sha=semantic_manifest_digest();
    if(manifest.isEmpty()||runtime.isEmpty()||script.isEmpty()){
        update_semantic_settings();QMessageBox::warning(this,"Semantic classification","Model assets or the inference runtime are missing.");return;
    }
    start(runtime,{script,"verify","--manifest",manifest,"--manifest-sha256",sha,"--device",semantic_device()},
        [this,sha](const QByteArray& raw){
            const auto result=json(raw);auto* status=findChild<QLabel*>("settingsSemanticStatus");
            const auto device=result.value("device").toString();
            if(!result.value("verified").toBool()||result.value("manifest_sha256").toString()!=sha||
                (device!="cpu"&&device!="cuda")){
                if(status)status->setText("Verification failed");return;
            }
            if(status)status->setText(device=="cuda"?"Verified · CUDA":"Verified · CPU");
        },[this](const QString& error){
            if(auto* status=findChild<QLabel*>("settingsSemanticStatus"))status->setText("Verification failed");
            QMessageBox::warning(this,"Semantic classification",error);
        });
}
void Window::prepare_semantic_model(std::function<void()> continuation){
    if(process_.state()!=QProcess::NotRunning)return;
    if(!semantic_manifest().isEmpty()){if(continuation)continuation();else verify_semantic_configuration();return;}
    const auto runtime=semantic_runtime(),script=semantic_script();
    if(runtime.isEmpty()||script.isEmpty()){
        QMessageBox::warning(this,"Semantic classification","The packaged inference runtime is missing. Install a complete application package or configure the development runtime.");return;
    }
    if(QMessageBox::question(this,"Semantic classification","Download the default CLIP model (approximately 605 MB) to local application storage? Media files are never uploaded.",
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
    const auto destination=semantic_cache();
    if(auto* status=findChild<QLabel*>("settingsSemanticStatus"))status->setText("Preparing");
    start(runtime,{script,"prepare","--model-dir",destination},[this,continuation](const QByteArray& raw){
        const auto result=json(raw);const auto sha=result.value("manifest_sha256").toString();
        update_semantic_settings();
        if(!analysis_review::digest(sha)||semantic_manifest_digest()!=sha||semantic_manifest().isEmpty()){
            QMessageBox::warning(this,"Semantic classification","Model preparation did not publish verified assets.");return;
        }
        if(continuation)continuation();else verify_semantic_configuration();
    },[this](const QString& error){update_semantic_settings();QMessageBox::warning(this,"Semantic classification",error);});
}
void Window::inspect_semantic_classification(){
    if(process_.state()!=QProcess::NotRunning)return;
    QDialog dialog(this);dialog.setWindowTitle("Semantic Classification");dialog.setMinimumWidth(400);
    auto* layout=new QVBoxLayout(&dialog);
    auto* group=new QFrame;group->setObjectName("settingsGroup");auto* rows=new QVBoxLayout(group);
    rows->setContentsMargins(12,8,12,8);rows->setSpacing(8);
    auto* classify=new QPushButton("Classify library");auto* open=new QPushButton("Open classification");
    mark_primary(classify);rows->addWidget(classify);rows->addWidget(open);layout->addWidget(group);
    int operation=0;
    connect(classify,&QPushButton::clicked,&dialog,[&]{operation=1;dialog.accept();});
    connect(open,&QPushButton::clicked,&dialog,[&]{operation=2;dialog.accept();});
    if(dialog.exec()!=QDialog::Accepted)return;
    if(operation==2){
        const auto database=QFileDialog::getOpenFileName(this,"Open classification",path(workspace_),"SQLite (*.sqlite)");
        if(!database.isEmpty())show_semantic_classification(database);return;
    }
    if(operation!=1)return;
    ensure_scan_environment([this]{prepare_semantic_model([this]{run_semantic_classification();});});
}
void Window::run_semantic_classification(){
    const auto root=scan_root();
    const auto workspace=QFileInfo(path(workspace_)).canonicalFilePath();
    const auto manifest=semantic_manifest(),sha=semantic_manifest_digest(),runtime=semantic_runtime(),script=semantic_script();
    if(process_.state()!=QProcess::NotRunning||root.isEmpty()||workspace.isEmpty()||!QFileInfo(root).isDir()||
        !QFileInfo(workspace).isDir()||LibraryView::within_root(root,workspace)||root.compare(workspace,Qt::CaseInsensitive)==0||
        manifest.isEmpty()||runtime.isEmpty()||script.isEmpty()||!analysis_review::digest(sha)){
        QMessageBox::warning(this,"Semantic classification","A valid library, separate private workspace and verified model installation are required.");return;
    }
    const auto out=QDir(workspace).filePath("semantic-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".sqlite");
    start(runtime,{script,"scan","--library",root,"--workspace",workspace,"--manifest",manifest,
        "--manifest-sha256",sha,"--device",semantic_device(),"--cli",exe("media_cli"),"--image-worker",exe("media_bmp_worker"),
        "--video-worker",exe("media_video_worker"),"--output",out},[this,out,sha,root](const QByteArray& raw){
        const auto result=json(raw);
        if(!result.value("complete").toBool()||!result.value("review_only").toBool()||
            result.value("mutation_authorized").toBool(true)||result.value("qualified_accuracy").toBool(true)||
            result.value("model_manifest_sha256").toString()!=sha||
            QFileInfo(out).canonicalFilePath().isEmpty()||
            QFileInfo(result.value("database").toString()).canonicalFilePath()!=QFileInfo(out).canonicalFilePath()){
            QMessageBox::warning(this,"Semantic Classification","Invalid classification evidence.");return;
        }
        if(scan_active_){scan_database_=out;scan_result_source_=root;auto summary=result;summary.insert("library",root);show_scan_evidence(summary);}
        else show_semantic_classification(out);
    },[this](const QString& error){if(scan_active_)append(error);else QMessageBox::warning(this,"Semantic classification",error);});
}

void Window::show_semantic_classification(const QString& database){
    const auto connection="semantic-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString error;
    {
        auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
        db.setConnectOptions("QSQLITE_OPEN_READONLY");db.setDatabaseName(database);
        if(!db.open())error=db.lastError().text();
        else{
            QSqlQuery meta(db);
            QHash<QString,QString> metadata;
            if(!meta.exec("SELECT key,value FROM metadata LIMIT 32"))error=meta.lastError().text();
            else while(meta.next())metadata.insert(meta.value(0).toString(),meta.value(1).toString());
            const QStringList categories{"People","Nature","City","Animals","Food","Travel","Sports","Documents","Screenshots","Objects","Uncertain","Unsupported","Failed"};
            bool totalOk=false;const auto total=metadata.value("files").toLongLong(&totalOk);
            if(error.isEmpty()&&(metadata.value("schema")!="1"||metadata.value("status")!="complete"||
                metadata.value("review_only")!="true"||metadata.value("mutation_authorized")!="false"||
                metadata.value("qualified_accuracy")!="false"||!analysis_review::digest(metadata.value("model_sha256"))||
                !totalOk||total<0||total>2000000))error="Incomplete or invalid classification database";
            QHash<QString,qint64> counts;qint64 sum=0;
            if(error.isEmpty()){
                QSqlQuery totals(db);
                if(!totals.exec("SELECT category,count(*) FROM classification GROUP BY category"))error=totals.lastError().text();
                else while(totals.next()){
                    const auto category=totals.value(0).toString();const auto count=totals.value(1).toLongLong();
                    if(!categories.contains(category)||count<0||count>total-sum){error="Invalid classification group";break;}
                    counts.insert(category,count);sum+=count;
                }
                if(error.isEmpty()&&sum!=total)error="Classification coverage mismatch";
            }
            if(error.isEmpty()){
                QDialog dialog(this);dialog.setWindowTitle("Semantic Classification");dialog.resize(960,620);
                auto* layout=new QVBoxLayout(&dialog);
                auto* heading=new QLabel(QString("%1 files · %2").arg(total).arg(metadata.value("library")));
                heading->setTextFormat(Qt::PlainText);layout->addWidget(heading);
                auto* scope=new QLabel("Visual themes · relative model scores · video representative frame only · audio unclassified");
                scope->setWordWrap(true);layout->addWidget(scope);
                auto* filter=new QComboBox;filter->addItem(QString("All (%1)").arg(total),QString());
                for(const auto& category:categories)filter->addItem(QString("%1 (%2)").arg(category).arg(counts.value(category)),category);
                layout->addWidget(filter);
                auto* table=new QTableWidget;table->setColumnCount(5);
                table->setHorizontalHeaderLabels({"Path","Media","Theme","Score","Scope"});
                table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);
                table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
                for(int col=1;col<5;++col)table->horizontalHeader()->setSectionResizeMode(col,QHeaderView::ResizeToContents);
                layout->addWidget(table,1);
                auto* controls=new QHBoxLayout;auto* previous=new QPushButton("Previous");auto* next=new QPushButton("Next");
                auto* page=new QLabel;controls->addWidget(previous);controls->addWidget(next);controls->addWidget(page);controls->addStretch();layout->addLayout(controls);
                qint64 offset=0;constexpr int limit=200;
                const auto load=[&]{
                    table->setRowCount(0);previous->setEnabled(false);next->setEnabled(false);
                    const auto category=filter->currentData().toString();
                    const auto expected=category.isEmpty()?total:counts.value(category);
                    QSqlQuery query(db);
                    query.prepare(category.isEmpty()?"SELECT path,media,category,score,scope,sha FROM classification ORDER BY id LIMIT ? OFFSET ?":
                        "SELECT path,media,category,score,scope,sha FROM classification WHERE category=? ORDER BY id LIMIT ? OFFSET ?");
                    if(!category.isEmpty())query.addBindValue(category);
                    query.addBindValue(limit);query.addBindValue(offset);
                    if(!query.exec()){page->setText(query.lastError().text());return;}
                    while(query.next()){
                        const auto name=query.value(0).toString(),medium=query.value(1).toString(),theme=query.value(2).toString();
                        const auto score=query.value(3);const double value=score.toDouble();
                        if(name.isEmpty()||QDir::isAbsolutePath(name)||name.contains('\\')||name.contains(':')||
                            name.split('/').contains("..")||!categories.contains(theme)||
                            !QStringList{"image","video","audio"}.contains(medium)||
                            !analysis_review::digest(query.value(5).toString())||
                            (!score.isNull()&&(!std::isfinite(value)||value<0||value>1))){
                            table->setRowCount(0);page->setText("Invalid classification record");return;
                        }
                        const int row=table->rowCount();table->insertRow(row);
                        const QStringList cells{name,medium,theme,score.isNull()?QString("—"):QString::number(value,'f',3),query.value(4).toString()};
                        for(int col=0;col<cells.size();++col)table->setItem(row,col,new QTableWidgetItem(cells[col]));
                    }
                    const auto shown=table->rowCount();
                    page->setText(QString("%1–%2 of %3").arg(shown?offset+1:0).arg(offset+shown).arg(expected));
                    previous->setEnabled(offset>0);next->setEnabled(offset+shown<expected&&shown==limit);
                };
                connect(filter,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,[&](int){offset=0;load();});
                connect(previous,&QPushButton::clicked,&dialog,[&]{offset=qMax<qint64>(0,offset-limit);load();});
                connect(next,&QPushButton::clicked,&dialog,[&]{offset+=limit;load();});
                load();dialog.exec();
            }
        }
    }
    QSqlDatabase::removeDatabase(connection);
    if(!error.isEmpty())QMessageBox::warning(this,"Semantic Classification",error);
}
