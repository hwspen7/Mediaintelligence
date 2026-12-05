#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"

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


void Window::inspect_semantic_classification(){
    if(process_.state()!=QProcess::NotRunning)return;
    bool ok=false;
    const auto action=QInputDialog::getItem(this,"Semantic Classification","Operation",
        {"Classify library","Open classification","Prepare CLIP model"},0,false,&ok);
    if(!ok)return;
    if(action=="Open classification"){
        const auto database=QFileDialog::getOpenFileName(this,"Open classification",{},"SQLite (*.sqlite)");
        if(!database.isEmpty())show_semantic_classification(database);
        return;
    }
    const auto script=QDir(path(repo_)).filePath("intelligence/library_intelligence/semantic_classification.py");
    if(!QFileInfo(script).isFile()||!QFileInfo(path(python_)).isFile()){
        QMessageBox::warning(this,"Semantic Classification","Configure the repository and Python runtime in Settings.");return;
    }
    if(action=="Prepare CLIP model"){
        if(QMessageBox::question(this,"Prepare CLIP model","Download the pinned OpenAI CLIP checkpoint (approximately 605 MB) and its tokenizer from Hugging Face? No media is uploaded.",
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        const auto parent=QFileDialog::getExistingDirectory(this,"Model storage directory");
        if(parent.isEmpty())return;
        const auto modelDir=QDir(parent).filePath("clip-vit-base-patch32");
        if(QFileInfo::exists(modelDir)){QMessageBox::warning(this,"Prepare CLIP model","Choose a directory without an existing clip-vit-base-patch32 folder.");return;}
        start(path(python_),{script,"provision","--model-dir",modelDir},[this](const QByteArray& raw){
            const auto result=json(raw);
            const auto manifest=result.value("manifest").toString(),sha=result.value("manifest_sha256").toString();
            if(!analysis_review::digest(sha)||evidence_hash(manifest,65536)!=sha){
                QMessageBox::warning(this,"Prepare CLIP model","Model manifest verification failed.");return;
            }
            QMessageBox::information(this,"Model prepared","Manifest: "+manifest+"\nTrusted SHA-256: "+sha+
                "\nSelect this manifest when starting classification. The digest is also recorded in Diagnostics.");
        });
        return;
    }
    const auto root=QFileInfo(path(library_)).canonicalFilePath();
    const auto workspace=QFileInfo(path(workspace_)).canonicalFilePath();
    if(library_->text().trimmed().isEmpty()||workspace_->text().trimmed().isEmpty()||
        root.isEmpty()||workspace.isEmpty()||!QFileInfo(root).isDir()||!QFileInfo(workspace).isDir()||
        LibraryView::within_root(root,workspace)||root.compare(workspace,Qt::CaseInsensitive)==0){
        QMessageBox::warning(this,"Semantic Classification","Select a library folder and a separate private workspace.");return;
    }
    const auto manifest=QFileDialog::getOpenFileName(this,"Trusted CLIP manifest",{},"JSON (*.json)");
    if(manifest.isEmpty())return;
    const auto sha=QInputDialog::getText(this,"Trusted CLIP model","Expected manifest SHA-256",QLineEdit::Normal,{},&ok).trimmed().toLower();
    if(!ok)return;
    if(!analysis_review::digest(sha)||evidence_hash(manifest,65536)!=sha){
        QMessageBox::warning(this,"Semantic Classification","Model manifest identity mismatch.");return;
    }
    const auto device=QInputDialog::getItem(this,"Semantic Classification","Inference device",{"cpu","cuda"},0,false,&ok);
    if(!ok)return;
    const auto out=QDir(workspace).filePath("semantic-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".sqlite");
    start(path(python_),{script,"scan","--library",root,"--workspace",workspace,"--manifest",manifest,
        "--manifest-sha256",sha,"--device",device,"--cli",exe("media_cli"),"--image-worker",exe("media_bmp_worker"),
        "--video-worker",exe("media_video_worker"),"--output",out},[this,out,sha](const QByteArray& raw){
        const auto result=json(raw);
        if(!result.value("complete").toBool()||!result.value("review_only").toBool()||
            result.value("mutation_authorized").toBool(true)||result.value("qualified_accuracy").toBool(true)||
            result.value("model_manifest_sha256").toString()!=sha||
            QFileInfo(result.value("database").toString()).canonicalFilePath()!=QFileInfo(out).canonicalFilePath()){
            QMessageBox::warning(this,"Semantic Classification","Invalid classification evidence.");return;
        }
        show_semantic_classification(out);
    });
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
