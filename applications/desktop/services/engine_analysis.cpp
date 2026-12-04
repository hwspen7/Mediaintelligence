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
            if(bin_->text().trimmed().isEmpty()||workspace_->text().trimmed().isEmpty())return;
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
