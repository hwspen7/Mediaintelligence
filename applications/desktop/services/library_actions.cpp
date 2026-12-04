#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"

void Window::bind_library_actions(){
        connect(required_control("scanLibrary"),&QPushButton::clicked,this,[this]{
            if(!config()){QMessageBox::warning(this,"Configuration","Set paths and trusted model digest.");return;}
            const auto out=QFileDialog::getSaveFileName(this,"New review database",{},"SQLite (*.sqlite)");
            if(out.isEmpty()||QFileInfo::exists(out))return;
            groups_->clear();clear_dashboard();database_=out;review_root_=path(library_);page_offset_=0;previous_->setEnabled(false);next_->setEnabled(false);refresh_overview_rows();
            const auto script=QDir(path(repo_)).filePath("intelligence/library_intelligence/scale_library_review.py");
            start(path(python_),{script,"--cli",exe("media_cli"),"--review",exe("media_library_review"),
                "--image-worker",exe("media_bmp_worker"),"--video-worker",exe("media_video_worker"),
                "--workspace",path(workspace_),"--library",path(library_),"--model",path(model_),
                "--model-sha256",sha_->text(),"--dimensions",model_dimensions_->currentText(),"--output",out,"--mode","sparse"},
                [this](const QByteArray& b){if(json(b).value("complete").toBool())load_groups();});
        });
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
            if(database_.isEmpty()||!config())return;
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
