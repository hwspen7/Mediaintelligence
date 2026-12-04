#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"
#include <cmath>

namespace {
struct Workflow { const char* title; const char* key; };
const QList<Workflow> image_workflows{
    {"Version review (2–16 images)","version"}, {"C2PA provenance", "provenance"},
    {"Compression evidence", "compression"}, {"Upscale evidence", "upscale"},
    {"Forensic assessment", "forensics"}, {"Restoration preview", "restoration"},
    {"Precision comparison", "precisionreview"}, {"Image quality precision", "qualityprecision"},
    {"Learned image matching", "learned"}, {"Model localization", "localization"},
    {"Model precision review", "modelprecision"}, {"Registered RGB16 color", "colorprecision"},
    {"Binary model score", "binarymodel"},
    {"Native full-resolution reference quality", "native-reference"},
    {"Native sequence comparison", "native-sequence"},
    {"Native image similarity", "native-image-match"}
};
const QList<Workflow> video_workflows{
    {"All decoded frames: quality", "allframes"}, {"Streamed all-frame quality", "stream"},
    {"Edit and timeline review", "edits"}, {"Variable speed review", "variable"},
    {"Cross-rate review", "crossrate"}, {"Video and audio review", "audiovideo"},
    {"Reference quality", "videoref"}, {"HDR display color", "hdrcolor"},
    {"Native video similarity", "native-video-match"}, {"Video and audio quality", "native-av-quality"},
    {"Native timeline summary", "native-video-summary"}, {"Fixed-rate timeline review", "fixedtimeline"}
};
const QList<Workflow> audio_workflows{
    {"Semantic inference", "semantic"}, {"Index semantic reports", "semanticindex"},
    {"Search semantic index", "semanticsearch"}, {"Source separation", "separation"},
    {"Neural processing", "neural"}, {"Polyphonic comparison", "polyphonic"},
    {"Edit comparison", "audioedit"}, {"Reference quality", "audioquality"},
    {"Channel comparison", "channel"}, {"Audio/video fusion", "fusion"},
    {"PCM enhancement", "enhance"}, {"Streaming restoration", "streamrestore"},
    {"Native audio similarity", "native-audio-match"}
};
QStringList pair_filter(int medium){
    const auto images=LibraryView::patterns(LibraryView::Mode::Images);
    const auto videos=LibraryView::patterns(LibraryView::Mode::Videos);
    const auto audio=LibraryView::patterns(LibraryView::Mode::Audio);
    if(medium==0)return {"Images ("+images.join(' ')+")"};
    if(medium==1)return {"Videos ("+videos.join(' ')+")"};
    return {"Audio and video ("+(audio+videos).join(' ')+")"};
}
}

void Window::open_advanced_analysis(int medium){
    if(medium<0||medium>2||process_.state()!=QProcess::NotRunning)return;
    if(!QFileInfo(path(workspace_)).isDir()||!QFileInfo(path(library_)).isDir()){
        QMessageBox::warning(this,"Analysis","Configure a media library and private workspace in Settings.");return;
    }
    const auto& workflows=medium==0?image_workflows:medium==1?video_workflows:audio_workflows;
    QDialog dialog(this);dialog.setWindowTitle(medium==0?"Image analysis":medium==1?"Video analysis":"Audio analysis");
    dialog.resize(610,400);
    auto* layout=new QVBoxLayout(&dialog);
    auto* form=new QFormLayout;layout->addLayout(form);
    auto* type=new QComboBox;type->setObjectName("analysisWorkflow");
    for(const auto& item:workflows)type->addItem(QString::fromLatin1(item.title),QString::fromLatin1(item.key));
    form->addRow("Analysis",type);
    QStringList version_files;
    auto file_row=[&](const QString& label,const QString& filter,bool directory=false){
        auto* row=new QWidget;auto* h=new QHBoxLayout(row);h->setContentsMargins(0,0,0,0);
        auto* edit=new QLineEdit;edit->setReadOnly(true);h->addWidget(edit,1);
        auto* browse=new QPushButton("Browse");h->addWidget(browse);
        connect(browse,&QPushButton::clicked,&dialog,[this,edit,label,filter,directory,type,&version_files]{
            if(label=="Source"&&type->currentData().toString()=="version"){
                const auto files=QFileDialog::getOpenFileNames(this,"Select 2–16 trusted versions",path(library_),filter);
                if(!files.isEmpty()){version_files=files;edit->setText(QString("%1 selected images").arg(files.size()));}
                return;
            }
            const bool choose_directory=directory||(label=="Model or trust bundle"&&type->currentData().toString()=="semantic");
            auto selected=choose_directory?QFileDialog::getExistingDirectory(this,label,path(library_)):
                QFileDialog::getOpenFileName(this,label,path(library_),filter);
            if(!selected.isEmpty())edit->setText(selected);
        });
        form->addRow(label,row);return qMakePair(row,edit);
    };
    const auto primary=file_row("Source",medium==2?"All files (*)":pair_filter(medium).first());
    const auto secondary=file_row("Reference",pair_filter(medium).first());
    const auto model=file_row("Model or trust bundle","All files (*)");
    const auto manifest=file_row("Manifest","JSON (*.json)");
    const auto decoder=file_row("FFmpeg executable","Executables (*.exe);;All files (*)");
    const auto probe=file_row("FFprobe executable","Executables (*.exe);;All files (*)");
    auto* query=new QLineEdit;form->addRow("Search phrase",query);
    auto* method=new QComboBox;form->addRow("Method",method);
    auto* period_a=new QComboBox;auto* period_b=new QComboBox;
    for(auto* p:{period_a,period_b})for(const auto& value:{"250","1000","5000"})p->addItem(value);
    period_a->setCurrentText("1000");period_b->setCurrentText("1000");
    form->addRow("Source period (ms)",period_a);form->addRow("Target period (ms)",period_b);
    auto* source_space=new QComboBox;auto* reference_space=new QComboBox;
    for(auto* p:{source_space,reference_space})p->addItems({"srgb","display_p3","rec2020"});
    form->addRow("Source color space",source_space);form->addRow("Reference color space",reference_space);
    auto* source_transfer=new QComboBox;auto* reference_transfer=new QComboBox;
    for(auto* p:{source_transfer,reference_transfer})p->addItems({"srgb","linear","pq","hlg"});
    form->addRow("Source transfer",source_transfer);form->addRow("Reference transfer",reference_transfer);
    auto* source_peak=new QDoubleSpinBox;auto* reference_peak=new QDoubleSpinBox;
    auto* source_gamma=new QDoubleSpinBox;auto* reference_gamma=new QDoubleSpinBox;
    for(auto* p:{source_peak,reference_peak}){p->setRange(100,10000);p->setValue(1000);p->setSuffix(" nits");}
    for(auto* p:{source_gamma,reference_gamma}){p->setRange(1.0,2.5);p->setSingleStep(.05);p->setValue(1.2);}
    form->addRow("Source HLG peak",source_peak);form->addRow("Reference HLG peak",reference_peak);
    form->addRow("Source HLG gamma",source_gamma);form->addRow("Reference HLG gamma",reference_gamma);
    auto* note=new QLabel;note->setWordWrap(true);layout->addWidget(note);
    auto* trusted=new QCheckBox("I selected trusted local inputs and any required model assets.");
    layout->addWidget(trusted);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Cancel|QDialogButtonBox::Ok);
    buttons->button(QDialogButtonBox::Ok)->setText("Analyze");layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    const auto update=[=]{
        const auto key=type->currentData().toString();
        const bool pair=QStringList{"upscale","precisionreview","qualityprecision","learned","colorprecision","edits","variable",
            "crossrate","audiovideo","videoref","hdrcolor","polyphonic","audioedit","audioquality","channel","fusion",
            "native-reference","native-sequence","native-image-match","native-video-match","native-audio-match","fixedtimeline"}.contains(key);
        primary.first->setVisible(key!="semanticindex");
        if(auto* label=qobject_cast<QLabel*>(form->labelForField(primary.first))){
            label->setVisible(!primary.first->isHidden());
            label->setText(key=="semanticsearch"?"Evidence database":key=="version"?"Versions":"Source");
        }
        secondary.first->setVisible(pair);
        if(auto* label=form->labelForField(secondary.first))label->setVisible(pair);
        model.first->setVisible(QStringList{"provenance","learned","localization","modelprecision","binarymodel",
            "hdrcolor","semantic","neural","separation"}.contains(key));
        manifest.first->setVisible(QStringList{"learned","localization","modelprecision","semantic",
            "semanticindex","neural","separation"}.contains(key));
        for(auto* row:{model.first,manifest.first})
            if(auto* label=form->labelForField(row))label->setVisible(!row->isHidden());
        decoder.first->setVisible(QStringList{"videoref","hdrcolor","neural","separation","audioquality","streamrestore"}.contains(key));
        probe.first->setVisible(!decoder.first->isHidden());
        for(auto* row:{decoder.first,probe.first})
            if(auto* label=form->labelForField(row))label->setVisible(!row->isHidden());
        query->setVisible(key=="semanticsearch");
        if(auto* label=form->labelForField(query))label->setVisible(!query->isHidden());
        method->clear();
        if(key=="separation")method->addItems({"ica","hpss","onnx","hdemucs"});
        if(key=="neural")method->addItems({"dpdfnet","waveform","hdemucs"});
        if(key=="enhance"||key=="streamrestore")method->addItems({"Remove DC","Declick","50 Hz hum","60 Hz hum"});
        method->setVisible(method->count()>0);
        if(auto* label=form->labelForField(method))label->setVisible(!method->isHidden());
        const bool periods=key=="edits"||key=="crossrate"||key=="channel";
        for(auto* p:{period_a,period_b}){
            p->setVisible(periods);if(auto* label=qobject_cast<QLabel*>(form->labelForField(p))){
                label->setVisible(periods);
                label->setText(key=="channel"?(p==period_a?"Source channel":"Target channel"):
                    (p==period_a?"Source period (ms)":"Target period (ms)"));
            }
            p->clear();
            if(key=="channel")for(int i=1;i<=8;++i)p->addItem(QString::number(i));
            else for(const auto& value:{"250","1000","5000"})p->addItem(value);
            if(key!="channel")p->setCurrentText("1000");
        }
        const bool color=key=="colorprecision";
        for(QWidget* p:QList<QWidget*>{source_space,reference_space,source_transfer,reference_transfer,
            source_peak,reference_peak,source_gamma,reference_gamma}){
            const bool visible=color&&
                (p!=source_peak&&p!=source_gamma||source_transfer->currentText()=="hlg")&&
                (p!=reference_peak&&p!=reference_gamma||reference_transfer->currentText()=="hlg");
            p->setVisible(visible);if(auto* label=form->labelForField(p))label->setVisible(visible);
        }
        note->setText(key=="semanticsearch"?"Searches a completed local SQLite evidence index.":
            key=="semanticindex"?"Select the JSON catalog manifest. Reports must already exist and be bound to the library.":
            color?"Only registered RGB16 PNG inputs. Declare each color encoding explicitly; HLG also needs peak luminance and system gamma.":
            medium==1?"Isolated native decoding. Reports are evidence for review, not deletion authority.":
            "Only select media and external assets you trust. Analysis creates new evidence in the private workspace; model results are not certified accuracy.");
    };
    connect(type,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,[update](int){update();});update();
    for(auto* p:{source_transfer,reference_transfer})
        connect(p,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,[update](int){update();});
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        const auto key=type->currentData().toString();
        const auto source=primary.second->text(),reference=secondary.second->text();
        if(!trusted->isChecked()){QMessageBox::warning(&dialog,"Trusted inputs","Confirm the selected files are trusted local inputs.");return;}
        if((key!="semanticindex"&&key!="version"&&source.isEmpty())||(key=="version"&&(version_files.size()<2||version_files.size()>16))||
            (secondary.first->isVisible()&&reference.isEmpty())||
            (model.first->isVisible()&&model.second->text().isEmpty()&&key!="separation")||
            (manifest.first->isVisible()&&manifest.second->text().isEmpty()&&key!="separation")||
            (decoder.first->isVisible()&&(decoder.second->text().isEmpty()||probe.second->text().isEmpty()))||
            (key=="semanticsearch"&&query->text().trimmed().isEmpty())){
            QMessageBox::warning(&dialog,"Missing input","Select every required input for this workflow.");return;
        }
        if(key=="separation"&&(method->currentText()=="onnx"||method->currentText()=="hdemucs")&&model.second->text().isEmpty()){
            QMessageBox::warning(&dialog,"Model required","This method requires an approved local checkpoint.");return;
        }
        if(key=="separation"&&method->currentText()=="onnx"&&manifest.second->text().isEmpty()){
            QMessageBox::warning(&dialog,"Manifest required","Select the approved model manifest.");return;
        }
        if(key=="neural"&&method->currentText()=="waveform"&&manifest.second->text().isEmpty()){
            QMessageBox::warning(&dialog,"Manifest required","Select the waveform model manifest.");return;
        }
        if(key=="semanticindex"&&manifest.second->text().isEmpty()){
            QMessageBox::warning(&dialog,"Manifest required","Select the report catalog manifest.");return;
        }
        dialog.accept();
    });
    if(dialog.exec()!=QDialog::Accepted)return;
    const auto key=type->currentData().toString();
    const auto source=primary.second->text();
    const auto reference=secondary.first->isHidden()?QString{}:secondary.second->text();
    const auto selected_model=model.first->isHidden()?QString{}:model.second->text();
    const auto selected_manifest=manifest.first->isHidden()?QString{}:manifest.second->text();
    const auto ffmpeg=decoder.first->isHidden()?QString{}:decoder.second->text();
    const auto ffprobe=probe.first->isHidden()?QString{}:probe.second->text();
    const auto algorithm=method->currentText();
    const auto out=QDir(path(workspace_)).filePath("analysis-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto digest=[this](const QString& file){return evidence_hash(file,4ll*1024*1024*1024);};
    const auto finish=[this,key,out,source](const QByteArray& bytes){
        QByteArray display=bytes;
        QFile report(out+".json");
        if(QFileInfo(out+".json").isFile()&&report.size()<=8*1024*1024&&report.open(QIODevice::ReadOnly))display=report.readAll();
        else if(QFileInfo(out).isDir()){
            QFile evidence(QDir(out).filePath("evidence.json"));
            if(evidence.size()<=8*1024*1024&&evidence.open(QIODevice::ReadOnly))display=evidence.readAll();
        }
        QDialog result(this);result.setWindowTitle("Analysis: "+key);result.resize(770,560);
        auto* box=new QVBoxLayout(&result);
        auto* location=new QLabel(key=="semanticsearch"?"Read-only search result":
            "Evidence: "+(QFileInfo(out).isDir()?out:key=="semanticindex"?out+".sqlite":out+".json"));
        location->setTextInteractionFlags(Qt::TextSelectableByMouse);location->setWordWrap(true);box->addWidget(location);
        auto* view=new QPlainTextEdit;view->setReadOnly(true);
        QJsonParseError error{};auto doc=QJsonDocument::fromJson(display,&error);
        if(error.error==QJsonParseError::NoError&&doc.isObject()&&doc.object().value("segments").isArray()&&
            QStringList{"edits","variable","crossrate","audiovideo","fixedtimeline"}.contains(key)){
            const auto data=doc.object();
            const auto segments=data.value("segments").toArray();
            auto* timeline=new QTreeWidget;
            timeline->setObjectName("videoEditTimeline");
            timeline->setHeaderLabels({"Source time","Target time","Speed","Similarity"});
            timeline->setRootIsDecorated(false);
            const int source_period=data.value("source_period_ms").toInt(data.value("left_period_ms").toInt(data.value("period_ms").toInt(1000)));
            const int target_period=data.value("target_period_ms").toInt(data.value("right_period_ms").toInt(data.value("period_ms").toInt(1000)));
            for(int i=0;i<std::min(static_cast<int>(segments.size()),512);++i){
                const auto row=segments[i].toObject();
                const auto start=row.contains("source_first")?row.value("source_first").toInt(-1)*source_period:row.value("left_start_ms").toInt(-1);
                const auto end=row.contains("source_last")?row.value("source_last").toInt(-1)*source_period:row.value("left_end_ms").toInt(-1);
                const auto target=row.contains("target_first")?row.value("target_first").toInt(-1)*target_period:row.value("right_start_ms").toInt(-1);
                if(start<0||end<start||target<0)continue;
                auto* item=new QTreeWidgetItem(timeline,{QString("%1 – %2 s").arg(start/1000.0,0,'f',2).arg(end/1000.0,0,'f',2),
                    QString::number(target/1000.0,'f',2)+" s",
                    QString::number(row.value("speed_ratio").toDouble(1.0),'f',2)+"×",
                    QString::number(row.value("mean_similarity").toDouble(),'f',3)});
                item->setData(0,Qt::UserRole,start);
            }
            if(timeline->topLevelItemCount()){
                box->addWidget(timeline,1);
                auto* jump=new QPushButton("Open source frames at selected segment");
                box->addWidget(jump);
                connect(jump,&QPushButton::clicked,&result,[this,&result,timeline,source]{
                    const auto* selected=timeline->currentItem();if(!selected)return;
                    const auto second=selected->data(0,Qt::UserRole).toInt()/1000;
                    result.accept();
                    QTimer::singleShot(0,this,[this,source,second]{inspect_video_contact(source,(std::clamp(second/12,0,5460))*12);});
                });
            }else delete timeline;
        }
        view->setPlainText(display.isEmpty()?"Completed. The evidence file is shown above.":
            error.error==QJsonParseError::NoError?QString::fromUtf8(doc.toJson(QJsonDocument::Indented)):
            QString::fromUtf8(display.left(1024*1024)));
        box->addWidget(view);auto* close=new QDialogButtonBox(QDialogButtonBox::Close);box->addWidget(close);
        connect(close,&QDialogButtonBox::rejected,&result,&QDialog::reject);result.exec();
    };
    if(key.startsWith("native-")){
        const bool audio=key=="native-audio-match";
        const bool pair=key!="native-av-quality"&&key!="native-video-summary";
        const auto family_ok=[&](const QString& value){
            const auto pattern="*."+QFileInfo(value).suffix().toLower();
            const auto mode=medium==0?LibraryView::Mode::Images:medium==1?LibraryView::Mode::Videos:LibraryView::Mode::Audio;
            return LibraryView::patterns(mode).contains(pattern)||(audio&&LibraryView::patterns(LibraryView::Mode::Videos).contains(pattern));
        };
        if(!family_ok(source)||(pair&&!family_ok(reference))){
            QMessageBox::warning(this,"Native analysis","Select supported media for both inputs.");return;
        }
        auto args=worker_args(audio?QString("audio.mp4"):source);
        if(args.size()!=6){append("Native review worker unavailable");return;}
        args[5]=source;
        args[0]=key=="native-reference"?"image-reference-quality-appcontainer":
            key=="native-sequence"?"image-sequence-compare-appcontainer":
            key=="native-image-match"?"image-compare-appcontainer":
            key=="native-video-match"?"video-compare-appcontainer":
            key=="native-audio-match"?"audio-compare-appcontainer":
            key=="native-av-quality"?"video-quality-with-audio-appcontainer":"video-paged-summary-appcontainer";
        if(pair)args<<reference;
        const auto left=digest(source),right=pair?digest(reference):QString{};
        if(!analysis_review::digest(left)||(pair&&!analysis_review::digest(right))){
            QMessageBox::warning(this,"Native analysis","Input identity could not be verified.");return;
        }
        start(exe("media_cli"),args,[this,key,source,reference,left,right,pair,out](const QByteArray& bytes){
            if(evidence_hash(source,4ll*1024*1024*1024)!=left||
                (pair&&evidence_hash(reference,4ll*1024*1024*1024)!=right)){
                append("Native review inputs changed");return;
            }
            auto report=json(bytes);
            if(key=="native-image-match"){
                const auto fields=QString::fromUtf8(bytes).simplified().split(' ');
                bool score_ok=false,l_ok=false,r_ok=false,turn_ok=false,a_ok=false,b_ok=false;
                if(fields.size()!=6){append("Invalid native image match evidence");return;}
                const auto score=fields[0].toDouble(&score_ok);
                const auto l=fields[1].toInt(&l_ok),r=fields[2].toInt(&r_ok),turn=fields[3].toInt(&turn_ok);
                const auto a=fields[4].toInt(&a_ok),b=fields[5].toInt(&b_ok);
                if(!score_ok||!std::isfinite(score)||score<0||score>1||!l_ok||!r_ok||l<0||r<0||
                    !turn_ok||turn<0||turn>3||!a_ok||!b_ok||(a!=0&&a!=1)||(b!=0&&b!=1)){
                    append("Invalid native image match values");return;
                }
                report=QJsonObject{{"similarity",score},{"left_region",l},{"right_region",r},
                    {"quarter_turns",turn},{"left_cache_hit",a==1},{"right_cache_hit",b==1}};
            }
            if(report.isEmpty()||report.value("mutation_authorized").toBool(false)||
                (report.contains("complete")&&!report.value("complete").toBool())||
                (report.contains("source_sha256")&&report.value("source_sha256").toString()!=left)||
                (report.contains("left_sha256")&&report.value("left_sha256").toString()!=left)||
                (report.contains("right_sha256")&&report.value("right_sha256").toString()!=right)){
                append("Invalid or incomplete native review evidence");return;
            }
            if(key=="native-reference"&&(!analysis_review::accepted(report,left)||!report.value("mse").isDouble()||!report.value("ssim").isDouble())){
                append("Invalid reference quality evidence");return;
            }
            if(key=="native-sequence"&&(!report.value("complete").toBool()||!report.value("comparable").isBool()||
                report.value("left_sha256").toString()!=left||report.value("right_sha256").toString()!=right)){
                append("Invalid sequence comparison evidence");return;
            }
            if((key=="native-audio-match"||key=="native-video-match")&&
                (!report.value("mean_similarity").isDouble()||!report.value("left_coverage").isDouble()||!report.value("right_coverage").isDouble())){
                append("Invalid temporal match evidence");return;
            }
            if(key=="native-av-quality"&&(!analysis_review::accepted(report,left)||!report.value("complete").toBool()||!report.value("audio").isObject())){
                append("Invalid combined video and audio evidence");return;
            }
            if(key=="native-video-summary"&&(!report.value("samples").isDouble()||report.value("samples").toDouble()<=0||report.value("pages").toArray().isEmpty())){
                append("Invalid timeline summary");return;
            }
            // The older comparison protocols do not carry all identity fields.
            // Record the independently checked desktop input bindings explicitly.
            report.insert("qt_verified_source_sha256",left);
            if(pair)report.insert("qt_verified_reference_sha256",right);
            report.insert("review_only",true);report.insert("mutation_authorized",false);
            QFile file(out+".json");const auto raw=QJsonDocument(report).toJson(QJsonDocument::Indented);
            if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)||file.write(raw)!=raw.size()||!file.flush()){
                append("Unable to retain native review evidence");return;
            }
            file.close();
            analysis_review::show(this,QFileInfo(source).fileName(),report);
        });return;
    }
    if(medium==1&&key!="videoref"&&key!="hdrcolor"){
        auto args=worker_args(source);
        if(args.size()!=6||args[0]!="video"||!QFileInfo(exe("media_cli")).isFile()){
            QMessageBox::warning(this,"Video analysis","The isolated video runtime is unavailable.");return;
        }
        if(key=="allframes"||key=="stream")args[0]=key=="stream"?"video-quality-all-frames-stream-appcontainer":"video-quality-all-frames-appcontainer";
        else{
            if(reference==source||!QFileInfo(reference).isFile())return;
            args[0]=key=="edits"?"video-edit-review-appcontainer":key=="crossrate"?"video-cross-rate-review-appcontainer":
                key=="audiovideo"?"video-review-with-audio-appcontainer":key=="fixedtimeline"?"video-review-appcontainer":"video-variable-review-appcontainer";
            args<<reference;
            if(key=="edits"||key=="crossrate")args<<period_a->currentText()<<period_b->currentText();
        }
        const auto left=digest(source),right=reference.isEmpty()?QString{}:digest(reference);
        if(left.isEmpty()||(!reference.isEmpty()&&right.isEmpty()))return;
        const auto partial=key=="stream"?out+".jsonl.partial":QString{};
        if(!partial.isEmpty()){
            QFile reservation(partial);
            if(!reservation.open(QIODevice::WriteOnly|QIODevice::NewOnly)){
                append("Unable to reserve video stream evidence");return;
            }
        }
        start(exe("media_cli"),args,[this,finish,source,reference,left,right,out,key,partial](const QByteArray& bytes){
            if(evidence_hash(source,4ll*1024*1024*1024)!=left||(!reference.isEmpty()&&evidence_hash(reference,4ll*1024*1024*1024)!=right)){
                QMessageBox::warning(this,"Video analysis","Input changed during review.");return;
            }
            if(key=="stream"){
                QJsonObject footer;
                qint64 frames=0;bool header=false,ended=false;
                QFile input(partial);
                if(!input.open(QIODevice::ReadOnly)){append("Video stream evidence unavailable");return;}
                while(!input.atEnd()){
                    const auto line=input.readLine(256*1024+1);
                    if(line.isEmpty()||!line.endsWith('\n')||line.size()>256*1024){
                        append("Truncated or oversized video stream record");return;
                    }
                    if(line.trimmed().isEmpty())continue;
                    const auto row=json(line);
                    const auto kind=row.value("kind").toString();
                    if(!header){
                        if(kind!="header"||row.value("source_sha256").toString()!=left||
                            !row.value("review_only").toBool()||row.value("mutation_authorized").toBool(true)){
                            append("Invalid video stream header");return;
                        }
                        header=true;continue;
                    }
                    if(ended){append("Data after video stream footer");return;}
                    if(kind=="frame"&&row.value("index").toInteger(-1)==frames&&row.value("quality").isObject()){++frames;continue;}
                    if(kind=="footer"&&analysis_review::accepted(row,left)&&row.value("complete").toBool()&&
                        row.value("sample_count").toInteger(-1)==frames&&frames>0){footer=row;ended=true;continue;}
                    append("Invalid or discontinuous video quality stream");return;
                }
                if(!header||!ended){append("Incomplete video quality stream");return;}
                input.close();
                if(!QFile::rename(partial,out+".jsonl")){
                    append("Unable to publish complete video quality stream");return;
                }
                footer.insert("frame_evidence_path",out+".jsonl");
                analysis_review::show(this,QFileInfo(source).fileName(),footer);return;
            }
            QJsonParseError error{};
            const auto document=QJsonDocument::fromJson(bytes,&error);
            if(error.error!=QJsonParseError::NoError||!document.isObject()){
                QMessageBox::warning(this,"Video analysis","Native evidence is not a valid JSON report.");return;
            }
            QFile report(out+".json");
            if(!report.open(QIODevice::WriteOnly|QIODevice::NewOnly)||report.write(bytes)!=bytes.size()||!report.flush()){
                QMessageBox::warning(this,"Video analysis","Could not save the analysis evidence.");return;
            }
            finish(bytes);
        },{},partial);return;
    }
    if(!QFileInfo(path(python_)).isFile()||!QFileInfo(path(repo_)).isDir()){
        QMessageBox::warning(this,"Analysis","Configure Python and the analysis repository in Settings.");return;
    }
    QString script;QStringList args;
    const auto add=[&](const QString& flag,const QString& value){args<<"--"+flag<<value;};
    if(medium==0){
        script=key=="version"?"image_version_review.py":key=="provenance"?"image_provenance.py":
            key=="compression"?"image_compression_forensics.py":key=="upscale"?"image_upscale_forensics.py":
            key=="forensics"?"image_forensics.py":key=="restoration"?"image_restoration.py":
            key=="precisionreview"?"image_precision_review.py":key=="qualityprecision"?"image_quality_precision.py":
            key=="learned"?"image_learned_matching.py":key=="localization"?"image_localization.py":
            key=="modelprecision"?"image_model_precision.py":key=="colorprecision"?"image_color_precision.py":"image_binary_forensics.py";
        if(key=="version"){
            args<<"--images";args<<version_files;add("output",out+".json");args<<"--trusted-images";
        }else if(key=="precisionreview"){
            add("source",source);add("target",reference);add("output",out+".json");args<<"--trusted-images";
        }else if(key=="qualityprecision"){
            add("candidate",source);add("reference",reference);add("output",out+".json");args<<"--trusted-images";
        }else if(key=="colorprecision"){
            add("source",source);add("reference",reference);add("output",out+".json");
            add("source-sha256",digest(source));add("reference-sha256",digest(reference));
            add("source-space",source_space->currentText());add("reference-space",reference_space->currentText());
            add("source-transfer",source_transfer->currentText());add("reference-transfer",reference_transfer->currentText());
            if(source_transfer->currentText()=="hlg"){
                add("source-peak",QString::number(source_peak->value()));add("source-system-gamma",QString::number(source_gamma->value()));
            }
            if(reference_transfer->currentText()=="hlg"){
                add("reference-peak",QString::number(reference_peak->value()));add("reference-system-gamma",QString::number(reference_gamma->value()));
            }
            args<<"--trusted-registered-rgb16";
        }else if(key=="binarymodel"){
            add("source",source);add("source-sha256",digest(source));add("model",selected_model);
            add("output",out+".json");args<<"--trusted-images-and-model";
        }else if(key=="learned"||key=="localization"||key=="modelprecision"){
            add("source",source);add("model",selected_model);add("manifest",selected_manifest);
            add("model-sha256",digest(selected_model));add("manifest-sha256",digest(selected_manifest));
            if(key=="learned"){add("target",reference);add("output",out+".json");}
            else{
                add("source-sha256",digest(source));
                if(key=="localization")add("output",out);
                else{
                    add("report",out+".json");
                    QFile contract(selected_manifest);
                    if(!contract.open(QIODevice::ReadOnly)||contract.size()>65536){
                        QMessageBox::warning(this,"Model precision","Invalid model manifest.");return;
                    }
                    const auto manifest_data=QJsonDocument::fromJson(contract.readAll()).object();
                    const auto kind=manifest_data.value("kind").toString();
                    if(kind!="quality"&&kind!="restoration"){
                        QMessageBox::warning(this,"Model precision","Unsupported model contract.");return;
                    }
                    if(kind=="restoration")add("output",out+".png");
                }
            }
            args<<"--trusted-images-and-model";
        }else{
            add("source",source);add("source-sha256",digest(source));
            add("output",key=="restoration"?out+".png":out+".json");args<<"--trusted-images";
            if(key=="upscale"&&!reference.isEmpty()){add("reference",reference);add("reference-sha256",digest(reference));}
            if(key=="provenance"){add("anchors",selected_model);add("anchors-sha256",digest(selected_model));}
            if(key=="restoration")add("report",out+".json");
        }
    }else if(medium==1){
        script=key=="hdrcolor"?"hdr_display_color.py":"quality_reference_review.py";
        add("ffmpeg",ffmpeg);add("ffprobe",ffprobe);add("reference",source);add("candidate",reference);
        add("output",out+".json");args<<"--trusted-corpus";
        if(key=="hdrcolor"){add("profile",selected_model);add("profile-sha256",digest(selected_model));}
    }else{
        script=key.startsWith("semantic")?"audio_semantics.py":key=="separation"?"audio_source_separation.py":
            key=="neural"?"audio_neural_processing.py":key=="polyphonic"?"audio_polyphonic_review.py":
            key=="audioedit"?"audio_edit_review.py":key=="channel"?"audio_channel_review.py":
            key=="fusion"?"audio_visual_fusion.py":key=="enhance"?"audio_enhancement.py":
            key=="streamrestore"?"audio_stream_restore.py":"audio_reference_quality.py";
        if(key=="semantic"){
            args<<"infer";add("model",selected_model);add("manifest",selected_manifest);add("manifest-sha256",digest(selected_manifest));
            add("source",source);add("output",out+".json");args<<"--trusted-pcm";
        }else if(key=="semanticindex"){
            args<<"index";add("library",path(library_));add("manifest",selected_manifest);add("output",out+".sqlite");
        }else if(key=="semanticsearch"){
            args<<"search";add("database",source);add("query",query->text().trimmed());
        }else if(key=="separation"){
            add("ffmpeg",ffmpeg);add("ffprobe",ffprobe);add("source",source);add("output",out);
            add("method",algorithm);args<<"--trusted-corpus";
            if(!selected_model.isEmpty()){add("model",selected_model);add("model-sha256",digest(selected_model));}
            if(!selected_manifest.isEmpty()){add("model-manifest",selected_manifest);add("model-manifest-sha256",digest(selected_manifest));}
        }else if(key=="neural"){
            add("source",source);add("source-sha256",digest(source));add("output",out);add("scratch",path(workspace_));
            add("ffmpeg",ffmpeg);add("ffmpeg-sha256",digest(ffmpeg));add("ffprobe",ffprobe);add("ffprobe-sha256",digest(ffprobe));
            add("model",selected_model);add("model-sha256",digest(selected_model));add("method",algorithm);args<<"--trusted-corpus";
            if(!selected_manifest.isEmpty()){add("manifest",selected_manifest);add("manifest-sha256",digest(selected_manifest));}
        }else if(key=="polyphonic"){
            add("source",source);add("target",reference);add("output",out+".json");args<<"--trusted-pcm";
        }else if(key=="audioedit"||key=="channel"||key=="fusion"){
            const auto runtime=worker_args("audio.mp4");
            if(runtime.size()!=6){QMessageBox::warning(this,"Audio analysis","Isolated audio worker unavailable.");return;}
            add("cli",exe("media_cli"));add("worker",runtime[2]);add("workspace",path(workspace_));
            add("left",source);add("right",reference);add("output",out+".json");
            if(key=="channel"){add("left-channel",period_a->currentText());add("right-channel",period_b->currentText());}
        }else if(key=="enhance"||key=="streamrestore"){
            add("source",source);add("source-sha256",digest(source));add("output",out+".wav");add("report",out+".json");
            if(key=="enhance")args<<"--trusted-pcm";
            else{
                add("ffmpeg",ffmpeg);add("ffmpeg-sha256",digest(ffmpeg));add("ffprobe",ffprobe);
                add("ffprobe-sha256",digest(ffprobe));add("scratch",path(workspace_));args<<"--trusted-corpus";
            }
            if(algorithm=="Remove DC")args<<"--dc";
            else if(algorithm=="Declick")args<<"--declick";
            else add("hum",algorithm=="50 Hz hum"?"50":"60");
        }else{
            add("ffmpeg",ffmpeg);add("ffprobe",ffprobe);add("reference",source);add("candidate",reference);
            add("output",out+".json");args<<"--trusted-corpus";
        }
    }
    if(args.contains(QString{})){
        QMessageBox::warning(this,"Analysis","One of the input files could not be verified.");return;
    }
    const auto script_path=QDir(path(repo_)).filePath("intelligence/"+
        QString(medium==0?"image_forensics/":medium==1?"perceptual_quality/":"audio_intelligence/")+script);
    if(!QFileInfo(script_path).isFile()){
        QMessageBox::warning(this,"Analysis","The analysis module is missing from the configured repository.");return;
    }
    args.prepend(script_path);
    if(key=="version"||key=="semanticindex"){
        // These workflows verify each input and its bound manifest inside the analysis module.
    }
    start(path(python_),args,finish);
}
