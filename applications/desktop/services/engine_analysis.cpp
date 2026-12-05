#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"
#include "../sequence_review.hpp"

bool Window::match_page(const QString& database,const QString& library,qint64 offset,
        QList<MatchRow>& rows,bool& more,QString& error){
        rows.clear();more=false;error.clear();
        const auto connection="matches-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool ok=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
            db.setConnectOptions("QSQLITE_OPEN_READONLY");db.setDatabaseName(database);
            if(!db.open())error=db.lastError().text();
            else{
                QSqlQuery q(db);
                const auto root=QFileInfo(library).canonicalFilePath();
                if(!q.exec("SELECT value FROM metadata WHERE key='status'")||!q.next()||q.value(0).toString()!="complete")
                    error="Incomplete review database";
                else if(!q.exec("SELECT value FROM metadata WHERE key='library'")||!q.next()||root.isEmpty()||
                    QFileInfo(q.value(0).toString()).canonicalFilePath()!=root)
                    error="Review library mismatch";
                else{
                    q.prepare("SELECT e.kind,f.path,g.path,e.score,e.evidence,e.a,e.b,f.sha,g.sha FROM edge e JOIN file f ON f.id=e.a JOIN file g ON g.id=e.b ORDER BY e.a,e.b LIMIT ? OFFSET ?");
                    q.addBindValue(page_size_+1);q.addBindValue(offset);
                    if(!q.exec())error=q.lastError().text();
                    else{
                        ok=true;
                        while(q.next()){
                            if(rows.size()==page_size_){more=true;break;}
                            const auto kind=q.value(0).toString();
                            const auto raw=q.value(4).toByteArray();
                            const auto score=q.value(3).toDouble();
                            const auto e=json(raw);
                            const auto a=q.value(5).toLongLong(),b=q.value(6).toLongLong();
                            const auto left=e.value("catalog_left").toInteger(-1),right=e.value("catalog_right").toInteger(-1);
                            const auto path_a=q.value(1).toString(),path_b=q.value(2).toString();
                            if(raw.size()>1024*1024||e.isEmpty()||!std::isfinite(score)||score<0||score>1||
                                !analysis_review::digest(q.value(7).toString())||!analysis_review::digest(q.value(8).toString())||
                                QDir::isAbsolutePath(path_a)||QDir::isAbsolutePath(path_b)||
                                QDir::cleanPath(path_a).startsWith("../")||QDir::cleanPath(path_b).startsWith("../")||
                                (kind!="exact"&&!((left==a&&right==b)||(left==b&&right==a)))){
                                error="Invalid match evidence";ok=false;break;
                            }
                            auto record=e;
                            record.insert("catalog_file_a",path_a);
                            record.insert("catalog_file_b",path_b);
                            record.insert("catalog_sha256_a",q.value(7).toString());
                            record.insert("catalog_sha256_b",q.value(8).toString());
                            record.insert("catalog_kind",kind);
                            record.insert("catalog_score",score);
                            rows.push_back({kind,path_a,path_b,score,record});
                        }
                    }
                }
            }
        }
        QSqlDatabase::removeDatabase(connection);
        if(!ok){rows.clear();more=false;}
        return ok;
    }

void Window::show_matches(){
        if(database_.isEmpty()){append("Open a completed media review first");return;}
        QDialog dialog(this);dialog.setWindowTitle("Match evidence");dialog.resize(960,620);
        auto* layout=new QVBoxLayout(&dialog);
        auto* table=new QTableWidget;table->setColumnCount(4);
        table->setHorizontalHeaderLabels({"Match type","File A","File B","Score"});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        layout->addWidget(table,1);
        auto* controls=new QHBoxLayout;layout->addLayout(controls);
        auto* prev=new QPushButton("Previous");auto* next=new QPushButton("Next");auto* page=new QLabel;
        auto* details=new QPushButton("Details");details->setEnabled(false);
        controls->addWidget(prev);controls->addWidget(next);controls->addWidget(page);controls->addStretch();controls->addWidget(details);
        qint64 offset{};QList<MatchRow> rows;
        const auto load=[&]{
            bool more{};QString error;
            table->setRowCount(0);details->setEnabled(false);
            if(!match_page(database_,review_root_,offset,rows,more,error)){
                page->setText(error);prev->setEnabled(false);next->setEnabled(false);return;
            }
            table->setRowCount(static_cast<int>(rows.size()));
            for(qsizetype i=0;i<rows.size();++i){
                const auto& r=rows[i];QString type=r.kind;
                if(type=="sequence_full_review")type="Complete sequence";
                else if(type=="sequence_candidate")type="Similar sequence";
                else if(type=="still_sequence_frame_candidate")type="Partial frame";
                else if(type=="exr_structured_candidate")type="EXR structure";
                else type=analysis_review::label(type);
                const QStringList cells{type,r.left,r.right,QString::number(r.score,'f',6)};
                for(int c=0;c<4;++c)table->setItem(static_cast<int>(i),c,new QTableWidgetItem(cells[c]));
            }
            prev->setEnabled(offset>0);next->setEnabled(more);
            page->setText(QString("Rows %1–%2").arg(rows.isEmpty()?0:offset+1).arg(offset+rows.size()));
        };
        const auto open=[&]{
            const auto i=table->currentRow();
            if(i<0||i>=rows.size())return;
            analysis_review::show(&dialog,"Recorded match evidence (read-only)",rows[i].evidence);
        };
        connect(prev,&QPushButton::clicked,&dialog,[&]{offset=std::max<qint64>(0,offset-page_size_);load();});
        connect(next,&QPushButton::clicked,&dialog,[&]{offset+=page_size_;load();});
        connect(details,&QPushButton::clicked,&dialog,open);
        connect(table,&QTableWidget::cellDoubleClicked,&dialog,[&](int,int){open();});
        connect(table,&QTableWidget::currentCellChanged,&dialog,[&](int row,int,int,int){details->setEnabled(row>=0&&row<rows.size());});
        load();dialog.exec();
    }

void Window::inspect_native_report(QString source,QString expected,bool audio,bool all_frames){
        if(source.isEmpty())return;
        auto args=worker_args(audio?QString("audio.mp4"):source);
        if(args.isEmpty()){append("Analysis worker unavailable");return;}
        args[5]=source;
        if(audio)args[0]="audio-quality-appcontainer";
        else if(all_frames&&args[0]=="video")args[0]="video-quality-all-frames-appcontainer";
        else args[0]+="-quality-appcontainer";
        const auto before=evidence_hash(source);
        if(!expected.isEmpty()&&!before.isEmpty()&&before!=expected){append("Source changed; rescan before analysis");return;}
        if(expected.isEmpty())expected=before;
        start(exe("media_cli"),args,[this,source,expected](const QByteArray& b){
            const auto e=json(b);
            const auto sha=e.value("source_sha256").toString();
            // Large video/audio inputs use the fingerprint verified by the native worker.
            if(!analysis_review::accepted(e,sha)||(!expected.isEmpty()&&sha!=expected)){
                append("Analysis evidence invalid or source changed");return;
            }
            analysis_review::show(this,QFileInfo(source).fileName(),e);
        });
    }

void Window::inspect_sequence(bool semantic){
            if(!QFileInfo(exe("media_cli")).isFile()||workspace_->text().trimmed().isEmpty())return;
            const auto filter="Image sequences (*.gif *.png *.apng *.webp *.tif *.tiff *.jxl *.heic *.heif *.avif *.heics *.heifs *.avifs)";
            const auto source=QFileDialog::getOpenFileName(this,"Image sequence",path(library_),filter);
            if(source.isEmpty())return;
            const auto source_sha=evidence_hash(source);
            auto args=worker_args(source);
            if(source_sha.isEmpty()||args.isEmpty()||args[0]!="image"){append("Sequence source or worker unavailable");return;}
            if(!semantic){
                args[0]="image-sequence-analysis-jsonl-appcontainer";
                start(exe("media_cli"),args,[this,source_sha](const QByteArray& payload){
                    sequence_review::Evidence evidence;
                    if(!sequence_review::parse(payload,source_sha,{},{},evidence)){append("Sequence evidence invalid");return;}
                    sequence_review::show(this,evidence,false);
                });
                return;
            }
            const auto model=path(model_),model_sha=sha_->text();
            const auto size=QFileInfo(model).size();
            if(!sequence_review::digest(model_sha)||size<=0||size>128*1024*1024||evidence_hash(model)!=model_sha){
                append("Trusted ONNX model and matching digest required");return;
            }
            const auto reference=QFileDialog::getOpenFileName(this,"Reference sequence",path(library_),filter);
            if(reference.isEmpty())return;
            const auto reference_sha=evidence_hash(reference);if(reference_sha.isEmpty())return;
            const auto dimensions=model_dimensions_->currentText();
            const QStringList command{"--sequence-semantic",args[1],model,QString::number(size),model_sha,dimensions,"1",
                args[2],args[3],args[4],source,reference};
            start(exe("media_library_review"),command,[this,source_sha,reference_sha,model_sha](const QByteArray& payload){
                sequence_review::Evidence evidence;
                if(!sequence_review::parse(payload,source_sha,model_sha,reference_sha,evidence)){append("Semantic evidence invalid");return;}
                sequence_review::show(this,evidence,true);
            });
}

void Window::export_native_evidence(int medium,const QString& requested,const QString& supplied_source,int supplied_channel){
    if(process_.state()!=QProcess::NotRunning||workspace_->text().trimmed().isEmpty())return;
    const auto workspace=QFileInfo(path(workspace_)).canonicalFilePath();
    if(workspace.isEmpty()||!QFileInfo(workspace).isDir()){append("Private evidence workspace required");return;}
    struct Export {QString title,command,extension;};
    const QList<Export> images{
        {"Native RGB8 raster","image-rgb-appcontainer","rgb8"},
        {"Explicit color-managed RGB8 raster","image-color-managed-rgb-appcontainer","rgb8"},
        {"Full sequence frame evidence","image-sequence-jsonl-appcontainer","jsonl"},
        {"RAW sensor samples","image-native-raw-jsonl-appcontainer","jsonl"},
        {"OpenEXR channel blocks","image-native-exr-jsonl-appcontainer","jsonl"},
        {"TIFF native page statistics","image-native-tiff-jsonl-appcontainer","jsonl"},
        {"Compressed TIFF statistics","image-native-compressed-tiff-jsonl-appcontainer","jsonl"},
        {"DNG CFA block statistics","image-native-dng-blocks-jsonl-appcontainer","jsonl"},
        {"PFM floating-point statistics","image-native-pfm-jsonl-appcontainer","jsonl"},
        {"RGBE radiance statistics","image-native-rgbe-jsonl-appcontainer","jsonl"},
        {"PSD / PSB composite statistics","image-native-psd-jsonl-appcontainer","jsonl"},
        {"JPEG XR native statistics","image-native-jxr-jsonl-appcontainer","jsonl"}};
    const QList<Export> videos{{"Video sampled frame signatures","video-inspect-appcontainer","json"}};
    const QList<Export> audio{{"Audio fingerprint","audio-fingerprint-appcontainer","json"},
        {"Selected-channel audio fingerprint","audio-channel-fingerprint-appcontainer","json"}};
    if(medium<0||medium>2)return;
    const auto& choices=medium==0?images:medium==1?videos:audio;
    QStringList names;for(const auto& choice:choices)names<<choice.title;
    qsizetype index=-1;
    if(requested.isEmpty()){
        bool selected=false;
        const auto name=QInputDialog::getItem(this,"Native evidence export","Evidence type",names,0,false,&selected);
        if(!selected)return;
        index=names.indexOf(name);
    }else{
        for(qsizetype i=0;i<choices.size();++i)if(choices[i].command==requested){index=i;break;}
    }
    if(index<0)return;
    const auto spec=choices[index];
    auto patterns=LibraryView::patterns(medium==0?LibraryView::Mode::Images:medium==1?LibraryView::Mode::Videos:LibraryView::Mode::Audio);
    if(medium==2)patterns+=LibraryView::patterns(LibraryView::Mode::Videos);
    const auto source=supplied_source.isEmpty()?QFileDialog::getOpenFileName(this,spec.title,path(library_),
        "Supported media ("+patterns.join(' ')+")"):supplied_source;
    if(source.isEmpty()||!patterns.contains("*."+QFileInfo(source).suffix().toLower()))return;
    if(LibraryView::within_root(QFileInfo(source).absolutePath(),workspace)){
        QMessageBox::warning(this,"Evidence export","Use an evidence workspace outside the source folder.");return;
    }
    auto args=worker_args(medium==2?QString("audio.mp4"):source);
    const auto sha=evidence_hash(source,8ll*1024*1024*1024);
    if(args.size()!=6||!analysis_review::digest(sha)){append("Source or native runtime unavailable");return;}
    args[0]=spec.command;args[5]=source;
    int channel=0;
    if(spec.command=="audio-channel-fingerprint-appcontainer"){
        if(supplied_channel){
            if(supplied_channel<1||supplied_channel>8)return;
            channel=supplied_channel;
        }else{
            bool channel_selected=false;
            channel=QInputDialog::getInt(this,"Audio channel","Channel",1,1,8,1,&channel_selected);
            if(!channel_selected)return;
        }
        args<<QString::number(channel);
    }
    const auto out=QDir(workspace).filePath("native-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+"."+spec.extension);
    const auto partial=out+".partial";
    {
        QFile reserve(partial);
        if(!reserve.open(QIODevice::WriteOnly|QIODevice::NewOnly)){append("Evidence reservation failed");return;}
    }
    start(exe("media_cli"),args,[this,source,sha,out,partial,spec,medium,channel](const QByteArray&){
        if(evidence_hash(source,8ll*1024*1024*1024)!=sha){append("Source changed during export");return;}
        QFile file(partial);
        if(!file.open(QIODevice::ReadOnly)||file.size()<=0){append("Native evidence unavailable");return;}
        QJsonObject summary;
        if(spec.extension=="rgb8"){
            const auto header=file.readLine(64*1024);
            summary=json(header);
            const auto width=summary.value("width").toInteger(-1),height=summary.value("height").toInteger(-1);
            const auto bytes=summary.value("bytes").toInteger(-1);
            if(!header.endsWith('\n')||summary.value("source_sha256").toString()!=sha||
                !summary.value("review_only").toBool()||summary.value("transport").toString()!="rgb8"||
                summary.value("sample_domain").toString().isEmpty()||width<=0||height<=0||width>100000||height>100000||
                bytes!=width*height*3||file.size()-file.pos()!=bytes){
                append("Invalid RGB raster evidence");return;
            }
        }else if(spec.extension=="jsonl"){
            qint64 records=0,rows=0,metadata=0;bool ended=false;
            while(!file.atEnd()){
                const auto line=file.readLine(1024*1024+1);
                if(line.isEmpty()||!line.endsWith('\n')||line.size()>1024*1024){append("Invalid native record extent");return;}
                const auto row=json(line);const auto kind=row.value("kind").toString();
                if(ended||row.isEmpty()||row.value("mutation_authorized").toBool(false)){append("Invalid native evidence record");return;}
                if(kind=="footer"){
                    if(!row.value("complete").toBool()||!row.value("review_only").toBool()||
                        row.value("source_sha256").toString()!=sha||records<=0){append("Native evidence footer invalid");return;}
                    if(spec.command=="image-native-raw-jsonl-appcontainer"){
                        if(metadata!=1||row.value("rows").toInteger(-1)!=rows){append("Incomplete RAW rows");return;}
                    }else if(spec.command=="image-native-exr-jsonl-appcontainer"){
                        if(row.value("records").toInteger(-1)!=records){append("Incomplete EXR blocks");return;}
                    }else if(spec.command=="image-sequence-jsonl-appcontainer"){
                        if(row.value("frames").toInteger(-1)!=records){append("Incomplete sequence evidence");return;}
                    }else if(row.value("pages").toInteger(-1)!=records){append("Incomplete native pages");return;}
                    summary=row;ended=true;continue;
                }
                if(spec.command=="image-native-raw-jsonl-appcontainer"){
                    if(kind=="raw_metadata"&&metadata==0&&records==0){++metadata;continue;}
                    const auto n=row.value("rows").toInteger(-1);
                    if(kind!="raw_block"||metadata!=1||row.value("first_row").toInteger(-1)!=rows||n<=0||
                        !analysis_review::digest(row.value("sha256").toString())){append("Invalid RAW block");return;}
                    rows+=n;
                }else if(spec.command=="image-native-exr-jsonl-appcontainer"){
                    if(kind!="channel_block"){append("Invalid EXR channel block");return;}
                }else if(spec.command=="image-sequence-jsonl-appcontainer"){
                    if((kind!="animation"&&kind!="page")||row.value("index").toInteger(-1)!=records||
                        !analysis_review::digest(row.value("rgba16le_sha256").toString())){append("Invalid sequence frame");return;}
                }else if(kind!="page"||row.value("index").toInteger(-1)!=records){
                    append("Invalid native page index");return;
                }
                ++records;
            }
            if(!ended){append("Missing native evidence footer");return;}
            summary.insert("verified_records",records);
        }else{
            // Existing bounded fingerprint and signature JSON protocols.
            if(file.size()>64ll*1024*1024){append("Native JSON evidence exceeds review budget");return;}
            const auto report=json(file.readAll());
            const auto samples=report.value(medium==2?"frames":"samples").toArray();
            if(samples.isEmpty()||(medium==2&&(report.value("source_sha256").toString()!=sha||
                report.value("selected_channel").toInt(-1)!=channel||report.value("hop_ms").toInt()<=0))){
                append("Invalid media fingerprint or signature evidence");return;
            }
            for(const auto& sample:samples){
                if(medium==2){
                    const auto frame=sample.toArray();
                    if(frame.size()!=2||!frame[0].isDouble()||!frame[1].isString()||frame[1].toString().isEmpty()){
                        append("Invalid audio fingerprint frame");return;
                    }
                }else if(!sample.isObject()||sample.toObject().value("rgb").toArray().isEmpty()){
                    append("Invalid video signature frame");return;
                }
            }
            summary.insert("records",samples.size());
            summary.insert("sample_period_ms",report.value(medium==2?"hop_ms":"period_ms"));
            if(medium==2)summary.insert("selected_channel",channel);
        }
        file.close();
        if(!QFile::rename(partial,out)){append("Unable to publish native evidence");return;}
        summary.insert("qt_verified_source_sha256",sha);summary.insert("evidence_path",out);
        summary.insert("review_only",true);summary.insert("mutation_authorized",false);
        analysis_review::show(this,spec.title,summary);
    },{},partial);
}
