#include "../shell/main_window.hpp"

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
                "--model-sha256",sha_->text(),"--output",out,"--mode","sparse"},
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
            auto args=worker_args(item->data(0,Qt::UserRole).toString());
            if(args.isEmpty())return;
            args[0]+="-quality-appcontainer";
            start(exe("media_cli"),args,{});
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

