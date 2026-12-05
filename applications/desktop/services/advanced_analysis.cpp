#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"
#include <cmath>
#include <QStandardPaths>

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
    {"Spectral analysis","spectral"},
    {"Semantic inference", "semantic"}, {"Index semantic reports", "semanticindex"},
    {"Search semantic index", "semanticsearch"}, {"Source separation", "separation"},
    {"Neural processing", "neural"}, {"Polyphonic comparison", "polyphonic"},
    {"Edit comparison", "audioedit"}, {"Reference quality", "audioquality"},
    {"Channel comparison", "channel"}, {"Audio/video fusion", "fusion"},
    {"PCM enhancement", "enhance"}, {"Streaming restoration", "streamrestore"},
    {"Native audio similarity", "native-audio-match"}
};

}

void Window::open_advanced_analysis(int medium){
    if(medium<0||medium>2||process_.state()!=QProcess::NotRunning||service_active_||scan_active_||scan_worker_)return;
    const int kind=medium==0?ImageService:medium==1?VideoService:AudioService;
    select_service(kind);
    if(medium!=0&&services_[kind].results->count()==0)
        build_advanced_form(medium,library_view_->current_directory());
}
void Window::build_advanced_form(int medium,const QString& root){
    const int kind=medium==0?ImageService:medium==1?VideoService:AudioService;
    auto& workspaceView=services_[kind];
    while(workspaceView.results->count()){auto* old=workspaceView.results->widget(0);workspaceView.results->removeTab(0);delete old;}
    workspaceView.results->setProperty("configurationRoot",root);
    workspaceView.summary->setText(workspaceView.operation->currentText());
    auto* panel=new QWidget;panel->setAutoFillBackground(true);
    auto* layout=new QVBoxLayout(panel);layout->setContentsMargins(8,8,8,8);layout->setSpacing(6);
    auto* fields=new QWidget(panel);
    auto* form=new QFormLayout(fields);form->setContentsMargins(0,0,0,0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addWidget(fields);
    const auto& workflows=medium==0?image_workflows:medium==1?video_workflows:audio_workflows;
    auto* type=new QComboBox(panel);type->setObjectName("analysisWorkflow");
    const auto selectedKey=workspaceView.operation->currentData().toString();
    for(const auto& item:workflows)if(QString::fromLatin1(item.key)==selectedKey)
        type->addItem(QString::fromLatin1(item.title),QString::fromLatin1(item.key));
    if(type->count()!=1){delete panel;service_status(kind,"Unknown analysis operation");return;}
    type->hide();
    const auto file_row=[&](const QString& label){
        auto* edit=new QLineEdit;edit->setPlaceholderText("Choose a file");form->addRow(label,edit);
        auto* browse=edit->addAction(style()->standardIcon(QStyle::SP_DialogOpenButton),QLineEdit::TrailingPosition);
        browse->setToolTip("Browse");
        connect(browse,&QAction::triggered,panel,[this,edit,root,label]{
            const auto folder=edit->text().isEmpty()?root:QFileInfo(edit->text()).absolutePath();
            const auto file=QFileDialog::getOpenFileName(this,label,folder);
            if(!file.isEmpty())edit->setText(QDir::toNativeSeparators(file));
        });
        return qMakePair(static_cast<QWidget*>(edit),edit);
    };
    const auto primary=file_row("Source");
    const auto secondary=file_row("Reference");
    primary.second->setObjectName("analysisSourcePath");
    secondary.second->setObjectName("analysisReferencePath");
    for(auto* field:{primary.second,secondary.second}){
        field->setReadOnly(true);field->setPlaceholderText("Select from the Library collection");
        for(auto* action:field->actions())action->setVisible(false);
    }
    const auto model=file_row("Model or trust bundle");
    const auto manifest=file_row("Manifest");
    const auto decoder=file_row("FFmpeg executable");
    const auto probe=file_row("FFprobe executable");
    primary.second->setText(workspaceView.source->text());secondary.second->setText(workspaceView.reference->text());
    const auto executable=[](const QString& name){
        const QDir app(QCoreApplication::applicationDirPath());
        for(const auto& candidate:{app.filePath(name),app.filePath("runtime/ffmpeg/"+name),app.filePath("runtime/ffmpeg/bin/"+name)})
            if(QFileInfo(candidate).isFile())return candidate;
        return QStandardPaths::findExecutable(name);
    };
    decoder.second->setText(executable("ffmpeg.exe"));probe.second->setText(executable("ffprobe.exe"));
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
    auto* trusted=new QCheckBox("Trusted local PCM WAV");
    trusted->setObjectName("advancedTrustedInputs");
    layout->addWidget(trusted);
    auto* analyze=new QPushButton("Analyze");analyze->setObjectName("advancedServiceRun");analyze->hide();layout->addWidget(analyze);
    layout->addStretch(1);
    workspaceView.results->addTab(panel,"Configuration");
    const auto update=[=]{
        const auto key=type->currentData().toString();
        const bool pair=QStringList{"upscale","precisionreview","qualityprecision","learned","colorprecision","edits","variable",
            "crossrate","audiovideo","videoref","hdrcolor","polyphonic","audioedit","audioquality","channel","fusion",
            "native-reference","native-sequence","native-image-match","native-video-match","native-audio-match","fixedtimeline"}.contains(key);
        primary.first->setVisible(key!="semanticindex");
        if(auto* label=qobject_cast<QLabel*>(form->labelForField(primary.first))){
            label->setVisible(!primary.first->isHidden());
            label->setText(key=="semanticsearch"?"Evidence database":key=="version"?"Versions (separate with |)":"Source");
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
        trusted->setVisible(key=="spectral");
        note->setVisible(key=="spectral");
        note->setText(key=="spectral"?"PCM WAV · mono or stereo · 1–120 seconds, subject to the sample budget.":key=="semanticsearch"?"Searches a completed local SQLite evidence index.":
            key=="semanticindex"?"Select the JSON catalog manifest. Reports must already exist and be bound to the library.":
            color?"Only registered RGB16 PNG inputs. Declare each color encoding explicitly; HLG also needs peak luminance and system gamma.":
            medium==1?"Isolated native decoding. Reports are evidence for review, not deletion authority.":
            "Only select media and external assets you trust. Analysis creates new evidence in the private workspace; model results are not certified accuracy.");
    };
    connect(type,qOverload<int>(&QComboBox::currentIndexChanged),panel,[update](int){update();});update();
    for(auto* p:{source_transfer,reference_transfer})
        connect(p,qOverload<int>(&QComboBox::currentIndexChanged),panel,[update](int){update();});
    connect(analyze,&QPushButton::clicked,panel,[=,this]{
        if(service_active_||scan_active_||scan_worker_||process_.state()!=QProcess::NotRunning){service_status(kind,"Another operation is running");return;}
        if(root!=library_view_->current_directory()){service_status(kind,"Library folder changed; configure again");return;}
        const auto key=type->currentData().toString();
        const auto resolve=[&](const QString& input,bool allowWorkspace=false){
            if(input.trimmed().isEmpty())return QString();
            const QFileInfo info(QDir(root).absoluteFilePath(input.trimmed()));
            const auto file=info.canonicalFilePath();
            if(!info.isFile()||info.isSymLink()||file.isEmpty())return QString();
            const auto required=medium==1?LibraryView::Mode::Videos:LibraryView::Mode::Audio;
            return library_view_->analysis_matches(file,required)||(allowWorkspace&&LibraryView::within_root(path(workspace_),file))?file:QString();
        };
        QStringList version_files;
        if(key=="version"){
            for(const auto& name:primary.second->text().split('|',Qt::SkipEmptyParts)){
                const auto file=resolve(name);if(file.isEmpty()||version_files.contains(file)){service_status(kind,"Invalid or repeated version file");return;}version_files<<file;
            }
        }
        const auto source=key=="version"||key=="semanticindex"?QString():resolve(primary.second->text(),key=="semanticsearch");
        const auto reference=secondary.first->isHidden()?QString():resolve(secondary.second->text());
        if(!trusted->isHidden()&&!trusted->isChecked()){service_status(kind,"Confirm trusted PCM input");return;}
        if((key!="semanticindex"&&key!="version"&&source.isEmpty())||(key=="version"&&(version_files.size()<2||version_files.size()>16))||
            (!secondary.first->isHidden()&&reference.isEmpty())||
            (!model.first->isHidden()&&model.second->text().trimmed().isEmpty()&&key!="separation")||
            (!manifest.first->isHidden()&&manifest.second->text().trimmed().isEmpty()&&key!="separation")||
            (!decoder.first->isHidden()&&(!QFileInfo(decoder.second->text()).isFile()||!QFileInfo(probe.second->text()).isFile()))||
            (key=="semanticsearch"&&query->text().trimmed().isEmpty())){
            service_status(kind,"Complete the required local inputs");return;
        }
        if(key=="separation"&&(method->currentText()=="onnx"||method->currentText()=="hdemucs")&&model.second->text().isEmpty()){
            service_status(kind,"Approved local checkpoint required");return;
        }
        if(((key=="separation"&&method->currentText()=="onnx")||(key=="neural"&&method->currentText()=="waveform"))&&manifest.second->text().isEmpty()){
            service_status(kind,"Approved model manifest required");return;
        }
    const auto selected_model=model.first->isHidden()?QString{}:model.second->text();
    const auto selected_manifest=manifest.first->isHidden()?QString{}:manifest.second->text();
    const auto ffmpeg=decoder.first->isHidden()?QString{}:decoder.second->text();
    const auto ffprobe=probe.first->isHidden()?QString{}:probe.second->text();
    const auto algorithm=method->currentText();
    const auto out=QDir(path(workspace_)).filePath("analysis-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto digest=[this](const QString& file){return evidence_hash(file,4ll*1024*1024*1024);};
    const auto finish=[this,kind,key,out](const QByteArray& bytes){
        QByteArray display=bytes;
        QFile report(out+".json");
        if(QFileInfo(out+".json").isFile()&&report.size()<=8*1024*1024&&report.open(QIODevice::ReadOnly))display=report.readAll();
        else if(QFileInfo(out).isDir()){
            QFile evidence(QDir(out).filePath("evidence.json"));
            if(evidence.size()<=8*1024*1024&&evidence.open(QIODevice::ReadOnly))display=evidence.readAll();
        }
        const auto data=json(display);
        if(data.isEmpty()){service_status(kind,"No valid structured evidence returned");return;}
        service_report(kind,data);
        if(data.value("segments").isArray()&&QStringList{"edits","variable","crossrate","audiovideo","fixedtimeline"}.contains(key)){
            const auto segments=data.value("segments").toArray();
            auto* timeline=new QTreeWidget;timeline->setObjectName("videoEditTimeline");
            timeline->setHeaderLabels({"Source time","Target time","Speed","Similarity"});
            timeline->setRootIsDecorated(false);timeline->setEditTriggers(QAbstractItemView::NoEditTriggers);
            const int source_period=data.value("source_period_ms").toInt(data.value("left_period_ms").toInt(data.value("period_ms").toInt(1000)));
            const int target_period=data.value("target_period_ms").toInt(data.value("right_period_ms").toInt(data.value("period_ms").toInt(1000)));
            for(int i=0;i<std::min(static_cast<int>(segments.size()),512);++i){
                const auto row=segments[i].toObject();
                const auto start=row.contains("source_first")?row.value("source_first").toInt(-1)*source_period:row.value("left_start_ms").toInt(-1);
                const auto end=row.contains("source_last")?row.value("source_last").toInt(-1)*source_period:row.value("left_end_ms").toInt(-1);
                const auto target=row.contains("target_first")?row.value("target_first").toInt(-1)*target_period:row.value("right_start_ms").toInt(-1);
                if(start<0||end<start||target<0)continue;
                new QTreeWidgetItem(timeline,{QString("%1 – %2 s").arg(start/1000.0,0,'f',2).arg(end/1000.0,0,'f',2),
                    QString::number(target/1000.0,'f',2)+" s",QString::number(row.value("speed_ratio").toDouble(1.0),'f',2)+"×",
                    QString::number(row.value("mean_similarity").toDouble(),'f',3)});
            }
            if(timeline->topLevelItemCount()){services_[kind].results->addTab(timeline,"Timeline");services_[kind].results->setCurrentWidget(timeline);}else delete timeline;
        }
    };
    if(key=="spectral"){
        if(QFileInfo(source).suffix().compare("wav",Qt::CaseInsensitive)!=0){service_status(kind,"Select a PCM WAV file");return;}
        const auto sourceSha=digest(source);
        if(!analysis_review::digest(sourceSha)){service_status(kind,"Audio identity unavailable");return;}
        const auto app=QDir(QCoreApplication::applicationDirPath());
        const auto privateRuntime=QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath("MediaIntelligence-ImageRuntime/Scripts/python.exe");
        const auto bundled=app.filePath("runtime/python/python.exe");
        const auto runtime=QFileInfo(bundled).isFile()?bundled:QFileInfo(privateRuntime).isFile()?privateRuntime:path(python_);
        const auto script=QDir(path(repo_)).filePath("intelligence/audio_intelligence/audio_preview.py");
        if(!QFileInfo(runtime).isFile()||!QFileInfo(script).isFile()){service_status(kind,"Audio analysis runtime unavailable");return;}
        service_start(kind,runtime,{script,"--source",source,"--source-sha256",sourceSha,"--output",out,"--trusted-pcm","--spectrum-only"},
            [this,kind,source,sourceSha,out](const QByteArray& bytes){
                if(!json(bytes).value("complete").toBool()||evidence_hash(source,4ll*1024*1024*1024)!=sourceSha){
                    service_status(kind,"Audio evidence incomplete or source changed");return;
                }
                show_spectral_report(out,sourceSha);
            });
        return;
    }
    if(key.startsWith("native-")){
        const bool audio=key=="native-audio-match";
        const bool pair=key!="native-av-quality"&&key!="native-video-summary";
        const auto family_ok=[&](const QString& value){
            const auto pattern="*."+QFileInfo(value).suffix().toLower();
            const auto mode=medium==0?LibraryView::Mode::Images:medium==1?LibraryView::Mode::Videos:LibraryView::Mode::Audio;
            return LibraryView::patterns(mode).contains(pattern)||(audio&&LibraryView::patterns(LibraryView::Mode::Videos).contains(pattern));
        };
        if(!family_ok(source)||(pair&&!family_ok(reference))){
            service_status(kind,"Select supported media for both inputs.");return;
        }
        auto args=worker_args(audio?QString("audio.mp4"):source);
        if(args.size()!=6){service_status(kind,"Native review worker unavailable");return;}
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
            service_status(kind,"Input identity could not be verified.");return;
        }
        service_start(kind,exe("media_cli"),args,[this,kind,key,source,reference,left,right,pair,out](const QByteArray& bytes){
            if(evidence_hash(source,4ll*1024*1024*1024)!=left||
                (pair&&evidence_hash(reference,4ll*1024*1024*1024)!=right)){
                service_status(kind,"Native review inputs changed");return;
            }
            auto report=json(bytes);
            if(key=="native-image-match"){
                const auto fields=QString::fromUtf8(bytes).simplified().split(' ');
                bool score_ok=false,l_ok=false,r_ok=false,turn_ok=false,a_ok=false,b_ok=false;
                if(fields.size()!=6){service_status(kind,"Invalid native image match evidence");return;}
                const auto score=fields[0].toDouble(&score_ok);
                const auto l=fields[1].toInt(&l_ok),r=fields[2].toInt(&r_ok),turn=fields[3].toInt(&turn_ok);
                const auto a=fields[4].toInt(&a_ok),b=fields[5].toInt(&b_ok);
                if(!score_ok||!std::isfinite(score)||score<0||score>1||!l_ok||!r_ok||l<0||r<0||
                    !turn_ok||turn<0||turn>3||!a_ok||!b_ok||(a!=0&&a!=1)||(b!=0&&b!=1)){
                    service_status(kind,"Invalid native image match values");return;
                }
                report=QJsonObject{{"similarity",score},{"left_region",l},{"right_region",r},
                    {"quarter_turns",turn},{"left_cache_hit",a==1},{"right_cache_hit",b==1}};
            }
            if(report.isEmpty()||report.value("mutation_authorized").toBool(false)||
                (report.contains("complete")&&!report.value("complete").toBool())||
                (report.contains("source_sha256")&&report.value("source_sha256").toString()!=left)||
                (report.contains("left_sha256")&&report.value("left_sha256").toString()!=left)||
                (report.contains("right_sha256")&&report.value("right_sha256").toString()!=right)){
                service_status(kind,"Invalid or incomplete native review evidence");return;
            }
            if(key=="native-reference"&&(!analysis_review::accepted(report,left)||!report.value("mse").isDouble()||!report.value("ssim").isDouble())){
                service_status(kind,"Invalid reference quality evidence");return;
            }
            if(key=="native-sequence"&&(!report.value("complete").toBool()||!report.value("comparable").isBool()||
                report.value("left_sha256").toString()!=left||report.value("right_sha256").toString()!=right)){
                service_status(kind,"Invalid sequence comparison evidence");return;
            }
            if((key=="native-audio-match"||key=="native-video-match")&&
                (!report.value("mean_similarity").isDouble()||!report.value("left_coverage").isDouble()||!report.value("right_coverage").isDouble())){
                service_status(kind,"Invalid temporal match evidence");return;
            }
            if(key=="native-av-quality"&&(!analysis_review::accepted(report,left)||!report.value("complete").toBool()||!report.value("audio").isObject())){
                service_status(kind,"Invalid combined video and audio evidence");return;
            }
            if(key=="native-video-summary"&&(!report.value("samples").isDouble()||report.value("samples").toDouble()<=0||report.value("pages").toArray().isEmpty())){
                service_status(kind,"Invalid timeline summary");return;
            }
            // The older comparison protocols do not carry all identity fields.
            // Record the independently checked desktop input bindings explicitly.
            report.insert("qt_verified_source_sha256",left);
            if(pair)report.insert("qt_verified_reference_sha256",right);
            report.insert("review_only",true);report.insert("mutation_authorized",false);
            QFile file(out+".json");const auto raw=QJsonDocument(report).toJson(QJsonDocument::Indented);
            if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)||file.write(raw)!=raw.size()||!file.flush()){
                service_status(kind,"Unable to retain native review evidence");return;
            }
            file.close();
            service_report(kind,report);
        });return;
    }
    if(medium==1&&key!="videoref"&&key!="hdrcolor"){
        auto args=worker_args(source);
        if(args.size()!=6||args[0]!="video"||!QFileInfo(exe("media_cli")).isFile()){
            service_status(kind,"The isolated video runtime is unavailable.");return;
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
                service_status(kind,"Unable to reserve video stream evidence");return;
            }
        }
        service_start(kind,exe("media_cli"),args,[this,kind,finish,source,reference,left,right,out,key,partial](const QByteArray& bytes){
            if(evidence_hash(source,4ll*1024*1024*1024)!=left||(!reference.isEmpty()&&evidence_hash(reference,4ll*1024*1024*1024)!=right)){
                service_status(kind,"Input changed during review.");return;
            }
            if(key=="stream"){
                QJsonObject footer;
                qint64 frames=0;bool header=false,ended=false;
                QFile input(partial);
                if(!input.open(QIODevice::ReadOnly)){service_status(kind,"Video stream evidence unavailable");return;}
                while(!input.atEnd()){
                    const auto line=input.readLine(256*1024+1);
                    if(line.isEmpty()||!line.endsWith('\n')||line.size()>256*1024){
                        service_status(kind,"Truncated or oversized video stream record");return;
                    }
                    if(line.trimmed().isEmpty())continue;
                    const auto row=json(line);
                    const auto recordKind=row.value("kind").toString();
                    if(!header){
                        if(recordKind!="header"||row.value("source_sha256").toString()!=left||
                            !row.value("review_only").toBool()||row.value("mutation_authorized").toBool(true)){
                            service_status(kind,"Invalid video stream header");return;
                        }
                        header=true;continue;
                    }
                    if(ended){service_status(kind,"Data after video stream footer");return;}
                    if(recordKind=="frame"&&row.value("index").toInteger(-1)==frames&&row.value("quality").isObject()){++frames;continue;}
                    if(recordKind=="footer"&&analysis_review::accepted(row,left)&&row.value("complete").toBool()&&
                        row.value("sample_count").toInteger(-1)==frames&&frames>0){footer=row;ended=true;continue;}
                    service_status(kind,"Invalid or discontinuous video quality stream");return;
                }
                if(!header||!ended){service_status(kind,"Incomplete video quality stream");return;}
                input.close();
                if(!QFile::rename(partial,out+".jsonl")){
                    service_status(kind,"Unable to publish complete video quality stream");return;
                }
                footer.insert("frame_evidence_path",out+".jsonl");
                service_report(kind,footer);return;
            }
            QJsonParseError error{};
            const auto document=QJsonDocument::fromJson(bytes,&error);
            if(error.error!=QJsonParseError::NoError||!document.isObject()){
                service_status(kind,"Native evidence is not a valid JSON report.");return;
            }
            QFile report(out+".json");
            if(!report.open(QIODevice::WriteOnly|QIODevice::NewOnly)||report.write(bytes)!=bytes.size()||!report.flush()){
                service_status(kind,"Could not save the analysis evidence.");return;
            }
            finish(bytes);
        },partial);return;
    }
    if(!QFileInfo(path(repo_)).isDir()){
        service_status(kind,"Configure Python and the analysis repository in Settings.");return;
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
                        service_status(kind,"Invalid model manifest.");return;
                    }
                    const auto manifest_data=QJsonDocument::fromJson(contract.readAll()).object();
                    const auto modelKind=manifest_data.value("kind").toString();
                    if(modelKind!="quality"&&modelKind!="restoration"){
                        service_status(kind,"Unsupported model contract.");return;
                    }
                    if(modelKind=="restoration")add("output",out+".png");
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
            args<<"index";add("library",root);add("manifest",selected_manifest);add("output",out+".sqlite");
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
            if(runtime.size()!=6){service_status(kind,"Isolated audio worker unavailable.");return;}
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
        service_status(kind,"One of the input files could not be verified.");return;
    }
    const auto script_path=QDir(path(repo_)).filePath("intelligence/"+
        QString(medium==0?"image_forensics/":medium==1?"perceptual_quality/":"audio_intelligence/")+script);
    if(!QFileInfo(script_path).isFile()){
        service_status(kind,"The analysis module is missing from the configured repository.");return;
    }
    args.prepend(script_path);
    if(key=="version"||key=="semanticindex"){
        // These workflows verify each input and its bound manifest inside the analysis module.
    }
    const auto packaged=QDir(QCoreApplication::applicationDirPath()).filePath("runtime/python/python.exe");
    const auto local=QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath("MediaIntelligence-ImageRuntime/Scripts/python.exe");
    const auto runtime=QFileInfo(packaged).isFile()?packaged:QFileInfo(local).isFile()?local:path(python_);
    service_start(kind,runtime,args,finish);
    });
    service_status(kind,"Configure inputs");
}
