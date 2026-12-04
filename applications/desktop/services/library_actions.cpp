#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"

void Window::bind_library_actions(){
        connect(required_control("scanLibrary"),&QPushButton::clicked,this,[this]{scan_library(false);});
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


void Window::inspect_read_only_inventory(){
    if(process_.state()!=QProcess::NotRunning)return;
    const auto root=QFileInfo(path(library_)).canonicalFilePath();
    const auto workspace=QFileInfo(path(workspace_)).canonicalFilePath();
    if(library_->text().trimmed().isEmpty()||workspace_->text().trimmed().isEmpty()||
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
        QFile input(partial);
        if(!input.open(QIODevice::ReadOnly)){append("Inventory evidence unavailable");return;}
        qint64 count=0,images=0,videos=0,audio=0;
        QJsonObject footer;bool ended=false;
        while(!input.atEnd()){
            const auto line=input.readLine(256*1024+1);
            if(line.isEmpty()||!line.endsWith('\n')||line.size()>256*1024){append("Incomplete inventory record");return;}
            const auto row=json(line);
            if(ended||row.isEmpty()||!row.value("review_only").toBool()||
                row.value("mutation_authorized").toBool(true)){append("Invalid inventory evidence");return;}
            const auto kind=row.value("kind").toString();
            if(kind=="footer"){
                if(!row.value("complete").toBool()||row.value("files").toInteger(-1)!=count){
                    append("Inventory coverage mismatch");return;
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
                append("Invalid read-only inventory file record");return;
            }
            ++count;
            if(media=="image")++images;else if(media=="video")++videos;else ++audio;
        }
        if(!ended){append("Inventory completion record missing");return;}
        input.close();
        if(!QFile::rename(partial,out)){append("Inventory evidence publication failed");return;}
        footer.insert("library",root);footer.insert("images",images);
        footer.insert("videos",videos);footer.insert("audio",audio);footer.insert("evidence_path",out);
        footer.insert("persistent_identity",false);
        analysis_review::show(this,"Read-only inventory",footer);
    },{},partial);
}

void Window::inspect_exact_duplicates(){
    if(process_.state()!=QProcess::NotRunning||library_->text().trimmed().isEmpty()||workspace_->text().trimmed().isEmpty())return;
    const auto root=QFileInfo(path(library_)).canonicalFilePath();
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
        QFile file(partial);
        if(!file.open(QIODevice::ReadOnly)){append("Exact review evidence unavailable");return;}
        const auto groups_line=QString::fromUtf8(file.readLine(256)).trimmed();
        const auto members_line=QString::fromUtf8(file.readLine(256)).trimmed();
        const auto groups=QRegularExpression("^Verified groups: ([0-9]+)$").match(groups_line);
        const auto members=QRegularExpression("^Members: ([0-9]+)$").match(members_line);
        bool groups_ok=false,members_ok=false;
        const auto expected_groups=groups.captured(1).toLongLong(&groups_ok),expected_members=members.captured(1).toLongLong(&members_ok);
        if(!groups_ok||!members_ok){append("Invalid exact review counts");return;}
        qint64 count=0,group_count=0,group_members=0;QString prior;
        QJsonArray preview;
        while(!file.atEnd()){
            const auto line=file.readLine(256*1024+1);
            if(!line.endsWith('\n')||line.size()>256*1024||line.size()<68||line.mid(64,2)!="  "){
                append("Invalid exact duplicate record");return;
            }
            const auto sha=QString::fromLatin1(line.left(64));
            auto filename=QString::fromUtf8(line.mid(66));filename.chop(1);if(filename.endsWith('\r'))filename.chop(1);
            if(!analysis_review::digest(sha)||filename.isEmpty()||(!prior.isEmpty()&&sha<prior)){
                append("Invalid exact duplicate group");return;
            }
            if(sha!=prior){
                if(!prior.isEmpty()&&group_members<2){append("Incomplete exact duplicate group");return;}
                prior=sha;++group_count;group_members=0;
            }
            ++count;++group_members;
            if(preview.size()<200)preview.append(QJsonObject{{"sha256",sha},{"path",filename}});
        }
        if(count!=expected_members||group_count!=expected_groups||(group_count&&group_members<2)){
            append("Exact review coverage mismatch");return;
        }
        file.close();
        if(!QFile::rename(partial,out)){append("Unable to publish exact duplicate evidence");return;}
        analysis_review::show(this,"Exact duplicate review",QJsonObject{{"library",root},{"groups",group_count},
            {"members",count},{"preview",preview},{"evidence_path",out},{"review_only",true},{"mutation_authorized",false}});
    },{},partial);
}

void Window::scan_library(bool advanced){
    if(process_.state()!=QProcess::NotRunning)return;
    if(!config()){QMessageBox::warning(this,"Configuration","Configure the native runtime and trusted primary model digest.");return;}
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
            if(!ok||!analysis_review::digest(digest)||evidence_hash(model,128ll*1024*1024)!=digest){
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
                if(!ok||!analysis_review::digest(digest)||evidence_hash(prior,8ll*1024*1024*1024)!=digest){
                    append("Prior precision database identity mismatch");return;
                }
                options<<"--image-precision-prior"<<prior<<"--image-precision-prior-sha256"<<digest;
            }
        }
    }
    const auto out=QFileDialog::getSaveFileName(this,"New review database",{},"SQLite (*.sqlite)");
    if(out.isEmpty()||QFileInfo::exists(out))return;
    const auto script=QDir(path(repo_)).filePath("intelligence/library_intelligence/scale_library_review.py");
    if(!QFileInfo(script).isFile()){append("Library analysis module missing");return;}
    groups_->clear();clear_dashboard();database_=out;review_root_=path(library_);page_offset_=0;
    previous_->setEnabled(false);next_->setEnabled(false);refresh_overview_rows();
    const QStringList args{script,"--cli",exe("media_cli"),"--review",exe("media_library_review"),
        "--image-worker",exe("media_bmp_worker"),"--video-worker",exe("media_video_worker"),
        "--workspace",path(workspace_),"--library",path(library_),"--model",path(model_),
        "--model-sha256",sha_->text(),"--dimensions",model_dimensions_->currentText(),"--output",out};
    start(path(python_),args+options,[this](const QByteArray& b){
        const auto result=json(b);
        if(result.value("complete").toBool()&&result.value("review_only").toBool()&&!result.value("mutation_authorized").toBool(true))
            load_groups();
        else append("Library report incomplete or invalid");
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
