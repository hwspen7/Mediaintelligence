#include "../shell/main_window.hpp"
#include "library_preview_runtime.hpp"
#include "../video_contact.hpp"

#ifdef MEDIA_AUDIO_PLAYBACK
#include "../audio_preview.hpp"
#endif

QString Window::evidence_hash(const QString& path,qint64 limit){
        QFile f(path);
        if(!f.open(QIODevice::ReadOnly)||f.size()>limit)return {};
        QCryptographicHash h(QCryptographicHash::Sha256);
        if(!h.addData(&f))return {};
        return QString::fromLatin1(h.result().toHex());
    }

void Window::show_image_maps(const QString& directory,const QString& expected){
        const QDir root(directory);
        QFile report(root.filePath("evidence.json"));
        if(!report.open(QIODevice::ReadOnly)||report.size()>8*1024*1024){append("Heatmap evidence unavailable");return;}
        const auto e=json(report.readAll());
        if(!e.value("complete").toBool()||e.value("source_sha256").toString()!=expected||
            !e.value("review_only").toBool()||e.value("mutation_authorized").toBool(true)){
            append("Heatmap evidence identity invalid");return;
        }
        QList<QJsonObject> records;QStringList names;
        const auto add=[&](const QString& prefix,const QJsonObject& group){
            for(auto it=group.begin();it!=group.end();++it){
                if(!it.value().isObject())continue;
                const auto row=it.value().toObject();const auto name=row.value("overlay").toString();
                if(!QRegularExpression("^[a-zA-Z0-9_-]+\\.png$").match(name).hasMatch())continue;
                const auto file=root.filePath(name);
                if(QFileInfo(file).isSymLink()||evidence_hash(file)!=row.value("overlay_sha256").toString()||
                    !QRegularExpression("^[0-9a-f]{64}$").match(row.value("overlay_sha256").toString()).hasMatch())continue;
                records.push_back(row);names.push_back(prefix+it.key());
            }
        };
        add("Quality / ",e.value("quality").toObject());
        const auto regions=e.value("registered").toArray();
        for(qsizetype i=0;i<regions.size();++i)add(QString("Region %1 / ").arg(i+1),regions[i].toObject());
        add("Forensics / ",e.value("forensics").toObject());
        add("Binary model / ",e.value("binary_forensics").toObject().value("maps").toObject());
        add("Dense localization / ",e.value("localization").toObject());
        if(records.isEmpty()){append("No verified heatmap overlays");return;}
        QDialog dialog(this);dialog.setWindowTitle("Image evidence heatmaps");dialog.resize(1050,800);
        auto* layout=new QVBoxLayout(&dialog);
        auto* choose=new QComboBox;choose->addItems(names);layout->addWidget(choose);
        auto* note=new QLabel;note->setWordWrap(true);layout->addWidget(note);
        auto* scroll=new QScrollArea;auto* picture=new QLabel;
        picture->setAlignment(Qt::AlignCenter);scroll->setWidget(picture);scroll->setWidgetResizable(true);
        layout->addWidget(scroll,1);
        auto* legend=new QLabel("Fixed TURBO scale: low (blue) to high (red); gray = unsupported. Scores are not authenticity proof.");
        legend->setWordWrap(true);layout->addWidget(legend);
        const auto load=[&](int i){
            if(i<0||i>=records.size())return;
            const auto row=records[i];const auto file=root.filePath(row.value("overlay").toString());
            if(evidence_hash(file)!=row.value("overlay_sha256").toString()){picture->clear();note->setText("Overlay changed");return;}
            QImageReader reader(file,"png");const auto size=reader.size();
            if(!size.isValid()||size.width()>1280||size.height()>1280){picture->clear();note->setText("Invalid overlay size");return;}
            const auto image=reader.read();
            if(image.isNull()){picture->clear();note->setText("Cannot load overlay");return;}
            picture->setPixmap(QPixmap::fromImage(image));
            const auto limits=row.value("display_limits").toArray();
            const auto units=row.value("units").toString();
            const auto range=limits.size()==2?QString(" [%1, %2]").arg(limits[0].toDouble()).arg(limits[1].toDouble()):QString{};
            note->setText(row.value("meaning").toString()+" | "+units+range+
                QString(" | Valid cells: %1/%2").arg(row.value("valid_cells").toInt()).arg(row.value("total_cells").toInt()));
        };
        connect(choose,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,load);load(0);dialog.exec();
    }

void Window::show_audio_database(const QString& database){
        QDialog dialog(this);dialog.setWindowTitle("Audio intelligence | read-only evidence");dialog.resize(940,620);
        auto* layout=new QVBoxLayout(&dialog);
        auto* note=new QLabel("Native and transformed-excerpt candidates. Review only; no archive or deletion authorization.");
        note->setWordWrap(true);layout->addWidget(note);
        auto* table=new QTableWidget;table->setColumnCount(3);table->setHorizontalHeaderLabels({"Channel","Source","Target"});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        layout->addWidget(table);
        auto* evidence=new QPlainTextEdit;evidence->setReadOnly(true);layout->addWidget(evidence);
        auto* actions=new QHBoxLayout;layout->addLayout(actions);
        auto* prev=new QPushButton("Previous");auto* next=new QPushButton("Next");auto* page=new QLabel;
        actions->addWidget(prev);actions->addWidget(next);actions->addWidget(page);actions->addStretch();
        qint64 offset{};QList<QStringList> rows;
        auto load=[&]{
            bool more{};QString error;
            table->setRowCount(0);evidence->clear();
            const bool ok=audio_page(database,path(library_),offset,rows,more,error);
            if(!ok){evidence->setPlainText(error);prev->setEnabled(false);next->setEnabled(false);return;}
            table->setRowCount(static_cast<int>(rows.size()));
            for(int i=0;i<rows.size();++i)for(int j=0;j<3;++j)table->setItem(i,j,new QTableWidgetItem(rows[i][j]));
            prev->setEnabled(offset>0);next->setEnabled(more);
            page->setText(QString("Rows %1–%2").arg(rows.isEmpty()?0:offset+1).arg(offset+rows.size()));
        };
        connect(prev,&QPushButton::clicked,&dialog,[&]{offset=std::max<qint64>(0,offset-page_size_);load();});
        connect(next,&QPushButton::clicked,&dialog,[&]{offset+=page_size_;load();});
        connect(table,&QTableWidget::currentCellChanged,&dialog,[&](int row,int,int,int){
            if(row>=0&&row<rows.size())evidence->setPlainText(rows[row][3]);
        });
        load();dialog.exec();
    }

bool Window::is_video(const QString& source){
        const auto suffix=QFileInfo(source).suffix().toLower();
        return QStringList{"mp4","mkv","mov","m4v","webm","avi","wmv","mpeg","mpg","mts","m2ts","3gp"}.contains(suffix);
    }

QStringList Window::worker_args(const QString& source)const{
        const bool video=is_video(source);
        const auto worker=exe(video?"media_video_worker":"media_bmp_worker");
        QFile file(worker);
        if(!file.open(QIODevice::ReadOnly)||file.size()<=0||file.size()>64*1024*1024)return {};
        const auto size=file.size();
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if(!hash.addData(&file)||file.size()!=size)return {};
        return {video?"video":"image",path(workspace_),worker,QString::number(size),QString::fromLatin1(hash.result().toHex()),source};
    }

void Window::inspect_quality(bool video){
        if(process_.state()!=QProcess::NotRunning)return;
        if(workspace_->text().trimmed().isEmpty()||bin_->text().trimmed().isEmpty()||
            !QFileInfo(path(workspace_)).isDir()||!QFileInfo(exe("media_cli")).isFile()){
            QMessageBox::warning(this,"Configuration","Configure the native runtime and private workspace first.");return;
        }
        const auto source=QFileDialog::getOpenFileName(this,video?"Video quality":"Image quality",path(library_),
            video?"Video (*.mp4 *.mkv *.mov *.m4v *.webm *.avi *.wmv *.mpeg *.mpg *.mts *.m2ts *.3gp)":
                "Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp)");
        if(source.isEmpty())return;
        if(is_video(source)!=video){QMessageBox::warning(this,"Media type","Select a supported media file.");return;}
        auto args=worker_args(source);
        if(args.isEmpty()){QMessageBox::warning(this,"Native runtime","The decoder worker is unavailable.");return;}
        args[0]+="-quality-appcontainer";
        start(exe("media_cli"),args,[this,video](const QByteArray& bytes){
            QDialog dialog(this);
            dialog.setWindowTitle(video?"Video quality":"Image quality");
            dialog.resize(740,560);
            auto* layout=new QVBoxLayout(&dialog);
            auto* evidence=new QPlainTextEdit;
            evidence->setReadOnly(true);
            evidence->setPlainText(QString::fromUtf8(QJsonDocument(json(bytes)).toJson(QJsonDocument::Indented)));
            layout->addWidget(evidence);
            auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close);
            layout->addWidget(buttons);
            connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
            dialog.exec();
        });
    }

void Window::inspect_image_precision(){
    if(process_.state()!=QProcess::NotRunning)return;
    const auto source=QFileDialog::getOpenFileName(this,"Native pixel precision",path(library_),
        "Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.dng *.exr *.webp *.avif *.heic *.jxl)");
    if(source.isEmpty())return;
    auto args=worker_args(source);
    if(args.size()!=6||args[0]!="image"){
        QMessageBox::warning(this,"Native pixel precision","The isolated image decoder is unavailable.");return;
    }
    const QFileInfo original(source);
    const auto size=original.size(),modified=original.lastModified().toMSecsSinceEpoch();
    const auto sha=evidence_hash(source,4ll*1024*1024*1024);
    if(sha.isEmpty())return;
    args[0]="image-precision-appcontainer";
    start(exe("media_cli"),args,[this,source,size,modified,sha](const QByteArray& bytes){
        const QFileInfo current(source);
        if(!current.isFile()||current.size()!=size||current.lastModified().toMSecsSinceEpoch()!=modified||
            evidence_hash(source,4ll*1024*1024*1024)!=sha){
            QMessageBox::warning(this,"Native pixel precision","The source changed during analysis.");return;
        }
        const auto report=json(bytes);
        if(!report.value("review_only").toBool()||report.value("pixel_domain").toString().isEmpty()||
            report.value("sample_statistics").toArray().isEmpty()){
            QMessageBox::warning(this,"Native pixel precision","Invalid pixel evidence.");return;
        }
        QDialog dialog(this);dialog.setWindowTitle("Native pixel precision");dialog.resize(740,560);
        auto* layout=new QVBoxLayout(&dialog);
        auto* scope=new QLabel("Native sample statistics and color domain. Spatial heatmaps remain RGB8 previews.");
        scope->setWordWrap(true);layout->addWidget(scope);
        auto* detail=new QPlainTextEdit;detail->setReadOnly(true);
        detail->setPlainText(QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Indented)));
        layout->addWidget(detail);dialog.exec();
    });
}

void Window::inspect_video_contact(const QString& selected,int first){
    if(process_.state()!=QProcess::NotRunning||first<0||first>65524)return;
    const auto source=selected.isEmpty()?QFileDialog::getOpenFileName(this,"Video contact sheet",path(library_),
        "Video (*.mp4 *.mkv *.mov *.m4v *.webm *.avi *.wmv *.mpeg *.mpg *.mts *.m2ts *.3gp)"):selected;
    if(source.isEmpty()||!is_video(source))return;
    const QFileInfo original(source);
    const auto size=original.size(),modified=original.lastModified().toMSecsSinceEpoch();
    const auto sha=evidence_hash(source);
    LibraryPreviewRuntime runtime;
    auto args=runtime.command(source,true,bin_->text().trimmed());
    if(sha.isEmpty()||args.size()!=7){QMessageBox::warning(this,"Video contact sheet","The source or isolated video runtime is unavailable.");return;}
    const auto program=args.takeFirst();
    args[0]="video-contact-page-appcontainer";
    args<<"1000"<<QString::number(first)<<"12";
    start(program,args,[this,source,sha,size,modified,first](const QByteArray& bytes){
        const QFileInfo current(source);
        if(!current.isFile()||current.size()!=size||current.lastModified().toMSecsSinceEpoch()!=modified||evidence_hash(source)!=sha){
            QMessageBox::warning(this,"Video contact sheet","The source changed during decoding.");return;
        }
        video_contact::Page page;
        if(!video_contact::parse(bytes,sha,first,page)){QMessageBox::warning(this,"Video contact sheet","Invalid isolated frame evidence.");return;}
        QDialog dialog(this);dialog.setWindowTitle("Video contact sheet");dialog.resize(900,620);
        auto* layout=new QVBoxLayout(&dialog);
        auto* title=new QLabel("One-second sampled frames · read-only review");layout->addWidget(title);
        auto* picture=new QLabel;picture->setAlignment(Qt::AlignCenter);picture->setMinimumHeight(280);layout->addWidget(picture,1);
        auto* position=new QLabel;layout->addWidget(position);
        auto* slider=new QSlider(Qt::Horizontal);slider->setRange(0,static_cast<int>(page.frames.size())-1);layout->addWidget(slider);
        auto* grid=new QGridLayout;layout->addLayout(grid);
        const auto display=[&](int index){
            if(index<0||index>=page.frames.size())return;
            const auto& frame=page.frames[index];
            picture->setPixmap(QPixmap::fromImage(frame.image).scaled(320,320,Qt::KeepAspectRatio,Qt::FastTransformation));
            position->setText(QString("Sample %1 · %2 s").arg(frame.sample+1).arg(frame.time_ms/1000.0,0,'f',2));
        };
        QTimer playback(&dialog);playback.setInterval(1000);
        connect(slider,&QSlider::valueChanged,&dialog,display);
        for(int i=0;i<page.frames.size();++i){
            const auto& frame=page.frames[i];
            auto* button=new QPushButton(QString::number(frame.time_ms/1000.0,'f',1)+" s");
            button->setIcon(QIcon(QPixmap::fromImage(frame.image).scaled(76,76,Qt::KeepAspectRatio,Qt::FastTransformation)));
            button->setIconSize(QSize(76,76));button->setMinimumHeight(83);
            grid->addWidget(button,i/4,i%4);
            connect(button,&QPushButton::clicked,&dialog,[slider,i]{slider->setValue(i);});
        }
        auto* controls=new QHBoxLayout;layout->addLayout(controls);
        auto* previous=new QPushButton("Previous frame"),*play=new QPushButton("Play samples"),*next=new QPushButton("Next frame");
        controls->addWidget(previous);controls->addWidget(play);controls->addWidget(next);
        connect(previous,&QPushButton::clicked,&dialog,[slider]{slider->setValue(std::max(0,slider->value()-1));});
        connect(next,&QPushButton::clicked,&dialog,[slider,&page]{slider->setValue(std::min(static_cast<int>(page.frames.size())-1,slider->value()+1));});
        connect(play,&QPushButton::clicked,&dialog,[&]{
            if(playback.isActive()){playback.stop();play->setText("Play samples");}
            else{if(slider->value()==slider->maximum())slider->setValue(0);playback.start();play->setText("Pause");}
        });
        connect(&playback,&QTimer::timeout,&dialog,[&]{
            if(slider->value()<slider->maximum())slider->setValue(slider->value()+1);
            else{playback.stop();play->setText("Play samples");}
        });
        auto* previous_page=new QPushButton("Previous 12"),*next_page=new QPushButton("Next 12");
        previous_page->setEnabled(first>0);next_page->setEnabled(page.more&&first+12<=65524);
        controls->addWidget(previous_page);controls->addWidget(next_page);
        auto* seek=new QSpinBox;seek->setRange(0,65524);seek->setValue(first);seek->setSuffix(" s");
        seek->setToolTip("Jump to a one-second sample");
        auto* go=new QPushButton("Go to time");
        controls->addWidget(seek);controls->addWidget(go);
        int requested=first;
        connect(previous_page,&QPushButton::clicked,&dialog,[&]{requested=first-12;dialog.accept();});
        connect(next_page,&QPushButton::clicked,&dialog,[&]{requested=first+12;dialog.accept();});
        connect(go,&QPushButton::clicked,&dialog,[&]{
            const int sample=seek->value(),target=(sample/12)*12;
            if(target==first){
                if(sample-first<page.frames.size())slider->setValue(sample-first);
                else QMessageBox::information(&dialog,"Video contact sheet","No sampled frame at that time.");
            }else{requested=target;dialog.accept();}
        });
        display(0);dialog.exec();
        if(requested!=first)QTimer::singleShot(0,this,[this,source,requested]{inspect_video_contact(source,requested);});
    });
}

void Window::preview_one(const QString& source,const QString& expected,std::function<void(QImage)> done){
        auto args=worker_args(source);
        if(args.isEmpty()){append("Worker unavailable");return;}
        args[0]+="-preview-appcontainer";
        start(exe("media_cli"),args,[this,expected,done=std::move(done)](const QByteArray& b){
            const auto preview_result=json(b);
            const int w=preview_result.value("width").toInt(),h=preview_result.value("height").toInt();
            const auto hex=preview_result.value("rgb_hex").toString().toLatin1();
            if(w<=0||h<=0||w>192||h>192||hex.size()!=w*h*6||preview_result.value("source_sha256").toString()!=expected){
                append("Preview evidence changed or malformed");return;
            }
            const auto rgb=QByteArray::fromHex(hex);
            if(rgb.size()!=w*h*3)return;
            const QImage image(reinterpret_cast<const uchar*>(rgb.constData()),w,h,w*3,QImage::Format_RGB888);
            done(image.copy());
        });
    }

void Window::show_pair(const QImage& source,const QImage& keeper){
        QDialog dialog(this);dialog.setWindowTitle("Isolated media previews");auto* layout=new QVBoxLayout(&dialog);
        auto* row=new QHBoxLayout;layout->addLayout(row);
        for(const auto& entry:{std::pair{QString("Archive candidate"),source},std::pair{QString("Keeper"),keeper}}){
            auto* col=new QVBoxLayout;row->addLayout(col);col->addWidget(new QLabel(entry.first));
            auto* picture=new QLabel;
            picture->setPixmap(QPixmap::fromImage(entry.second).scaled(384,384,Qt::KeepAspectRatio,Qt::SmoothTransformation));
            col->addWidget(picture);
        }
        auto* note=new QLabel("Image thumbnails or first sampled video frames only. Not complete playback or duplicate authority.");
        note->setWordWrap(true);layout->addWidget(note);
        auto* close=new QPushButton("Close");layout->addWidget(close);connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);
        dialog.exec();
    }

void Window::bind_media_actions(){
        connect(required_control("scanAudioLibrary"),&QPushButton::clicked,this,[this]{
            const auto args=worker_args("audio.mp4");
            if(args.isEmpty()||library_->text().trimmed().isEmpty()||repo_->text().trimmed().isEmpty()||python_->text().trimmed().isEmpty())return;
            const auto out=QFileDialog::getSaveFileName(this,"New audio review database",{},"SQLite (*.sqlite)");
            if(out.isEmpty()||QFileInfo::exists(out))return;
            start(path(python_),{QDir(path(repo_)).filePath("intelligence/audio_intelligence/scale_audio_review.py"),"--cli",exe("media_cli"),
                "--worker",args[2],"--worker-sha256",args[4],"--workspace",path(workspace_),"--library",path(library_),"--output",out,"--complex-edits"},
                [this,out](const QByteArray&){show_audio_database(out);});
        });
        connect(required_control("openAudioEvidence"),&QPushButton::clicked,this,[this]{
            if(library_->text().trimmed().isEmpty())return;
            const auto db=QFileDialog::getOpenFileName(this,"Open completed audio evidence",{},"SQLite (*.sqlite)");
            if(!db.isEmpty())show_audio_database(db);
        });
#ifdef MEDIA_AUDIO_PLAYBACK
        connect(required_control("audioAudition"),&QPushButton::clicked,this,[this]{
            if(python_->text().trimmed().isEmpty()||repo_->text().trimmed().isEmpty())return;
            if(QMessageBox::question(this,"Trusted PCM only","Select trusted integer PCM WAV originals and derivatives, not unknown downloads. This creates a temporary PCM16 audition without modifying the input.",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
            const auto a=QFileDialog::getOpenFileName(this,"Original PCM WAV",path(library_),"WAV (*.wav)");
            if(a.isEmpty())return;
            const auto b=QFileDialog::getOpenFileName(this,"Enhanced PCM WAV",path(library_),"WAV (*.wav)");
            if(b.isEmpty())return;
            auto hash=[](const QString& file){
                QFile input(file);if(!input.open(QIODevice::ReadOnly)||input.size()>128*1024*1024)return QString{};
                QCryptographicHash h(QCryptographicHash::Sha256);if(!h.addData(&input))return QString{};
                return QString::fromLatin1(h.result().toHex());
            };
            const auto sa=hash(a),sb=hash(b);if(sa.isEmpty()||sb.isEmpty())return;
            auto temp=std::make_shared<QTemporaryDir>();if(!temp->isValid())return;
            const auto script=QDir(path(repo_)).filePath("intelligence/audio_intelligence/audio_preview.py");
            const auto pa=temp->filePath("a"),pb=temp->filePath("b");
            start(path(python_),{script,"--source",a,"--source-sha256",sa,"--output",pa,"--trusted-pcm"},
                [this,temp,script,b,sb,sa,pa,pb](const QByteArray&){
                    start(path(python_),{script,"--source",b,"--source-sha256",sb,"--output",pb,"--trusted-pcm"},
                        [this,temp,sa,sb,pa,pb](const QByteArray&){
                            audio_preview::Clip left,right;
                            if(!audio_preview::load(pa,sa,left)||!audio_preview::load(pb,sb,right)){append("Audition evidence invalid");return;}
                            audio_preview::show(this,std::move(left),std::move(right));
                        });
                });
        });
#endif
        connect(required_control("imageHeatmaps"),&QPushButton::clicked,this,[this]{inspect_image_maps();});
        connect(required_control("imagePrecision"),&QPushButton::clicked,this,[this]{inspect_image_precision();});
        connect(required_control("audioQuality"),&QPushButton::clicked,this,[this]{
            if(workspace_->text().trimmed().isEmpty())return;
            const auto source=QFileDialog::getOpenFileName(this,"Audio quality review",path(library_),"Audio (*.wav *.mp3 *.m4a);;Video (*.mp4 *.mov *.m4v)");
            if(source.isEmpty())return;
            auto args=worker_args("audio.mp4");if(args.isEmpty())return;
            args[0]="audio-quality-appcontainer";args[5]=source;
            start(exe("media_cli"),args,[this](const QByteArray& b){
                QDialog dialog(this);dialog.setWindowTitle("Native audio quality diagnostics");dialog.resize(740,560);
                auto* layout=new QVBoxLayout(&dialog);auto* output=new QPlainTextEdit;output->setReadOnly(true);
                output->setPlainText(QString::fromUtf8(QJsonDocument(json(b)).toJson(QJsonDocument::Indented)));layout->addWidget(output);dialog.exec();
            });
        });
}


void Window::inspect_image_maps(const QString& selected){
            if(python_->text().trimmed().isEmpty()||repo_->text().trimmed().isEmpty()){QMessageBox::warning(this,"Image evidence","Configure the analysis repository and Python runtime in Settings.");return;}
            const auto cli=exe("media_cli"),worker=exe("media_bmp_worker");
            const auto cli_sha=evidence_hash(cli),worker_sha=evidence_hash(worker);
            if(cli_sha.isEmpty()||worker_sha.isEmpty()||!QFileInfo(path(workspace_)).isDir()){
                QMessageBox::warning(this,"Image evidence","Image heatmaps require a trusted native build and initialized workspace.");return;
            }
            if(QMessageBox::question(this,"Native image analysis","Use the configured native AppContainer decoder and export read-only RGB8 evidence? This does not certify HDR or ICC color fidelity.",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
            const auto source=selected.isEmpty()?QFileDialog::getOpenFileName(this,"Image to analyze",path(library_),"Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp)"):selected;
            if(source.isEmpty())return;
            const auto sha=evidence_hash(source);if(sha.isEmpty()){append("Source hash unavailable");return;}
            auto outbase=QFileDialog::getExistingDirectory(this,"Select evidence export folder",path(workspace_));
            if(outbase.isEmpty())return;
            const auto out=QDir(outbase).filePath("image-evidence-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
            QStringList args{QDir(path(repo_)).filePath("intelligence/image_forensics/image_evidence_maps.py"),"--source",source,
                "--source-sha256",sha,"--output",out,"--native-cli",cli,"--native-cli-sha256",cli_sha,
                "--native-worker",worker,"--native-worker-sha256",worker_sha,"--native-workspace",path(workspace_)};
            if(QMessageBox::question(this,"Registered comparison","Compare against another trusted image?",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes){
                const auto other=QFileDialog::getOpenFileName(this,"Reference image",path(library_),"Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp)");
                if(other.isEmpty())return;
                const auto hash=evidence_hash(other);if(hash.isEmpty()){append("Reference hash unavailable");return;}
                args<<"--reference"<<other<<"--reference-sha256"<<hash;
            }
            if(QMessageBox::question(this,"Optional AI model","Use an explicitly approved Detectra binary model file?",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes){
                const auto model=QFileDialog::getOpenFileName(this,"Select model",{},"ONNX (*.onnx)");
                if(model.isEmpty())return;
                args<<"--binary-model"<<model;
            }
            if(QMessageBox::question(this,"Optional localization model","Use a separately approved dense manipulation score model and its manifest?",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes){
                const auto model=QFileDialog::getOpenFileName(this,"Localization model",{},"ONNX (*.onnx)");
                if(model.isEmpty())return;
                const auto manifest=QFileDialog::getOpenFileName(this,"Localization manifest",{},"JSON (*.json)");
                if(manifest.isEmpty())return;
                const auto msha=evidence_hash(model),sha_manifest=evidence_hash(manifest);
                if(msha.isEmpty()||sha_manifest.isEmpty()){append("Localization asset hash unavailable");return;}
                args<<"--localization-model"<<model<<"--localization-model-sha256"<<msha
                    <<"--localization-manifest"<<manifest<<"--localization-manifest-sha256"<<sha_manifest;
            }
            start(path(python_),args,[this,out,sha](const QByteArray&){show_image_maps(out,sha);});
}

void Window::analyze_library_file(const QString& source,const QString& kind){
    if(process_.state()!=QProcess::NotRunning||!library_view_||!LibraryView::within_root(library_->text(),source))return;
    const auto actual=LibraryDetails::media_kind(source);
    if(actual.isEmpty())return;
    if(kind=="heatmaps"&&actual=="image"){inspect_image_maps(source);return;}
    if(kind!=actual&&!(actual=="video"&&(kind=="video-dense"||kind=="audio")))return;
    LibraryPreviewRuntime runtime;
    auto args=runtime.command(source,kind!="image",bin_->text().trimmed());
    if(args.size()!=7){QMessageBox::warning(this,"Analysis",runtime.error());return;}
    const auto program=args.takeFirst();
    args[0]=kind+"-quality-appcontainer";
    if(kind=="video-dense")args[0]="video-quality-dense-appcontainer";
    const QFileInfo original(source);
    const auto size=original.size(),modified=original.lastModified().toMSecsSinceEpoch();
    start(program,args,[this,source,kind,size,modified](const QByteArray& bytes){
        const QFileInfo current(source);
        if(!current.isFile()||current.size()!=size||current.lastModified().toMSecsSinceEpoch()!=modified){
            QMessageBox::warning(this,"Analysis","The selected file changed during analysis.");return;
        }
        const auto result=json(bytes);
        if(result.isEmpty()||!result.value("review_only").toBool()){
            QMessageBox::warning(this,"Analysis","The native engine returned invalid evidence.");return;
        }
        if(auto* panel=dynamic_cast<LibraryDetails*>(library_view_->findChild<QFrame*>("libraryDetails")))panel->show_analysis(source,kind,result);
    },[this,source](const QString& error){
        if(auto* panel=dynamic_cast<LibraryDetails*>(library_view_->findChild<QFrame*>("libraryDetails")))panel->show_analysis_error(source,error);
    });
}
