#include "../../../interfaces/storage_engine/media_formats.hpp"
#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"
#include "library_preview_runtime.hpp"
#include "../components/evidence_canvas.hpp"
#include <QStandardPaths>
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
    const auto fail=[this](const QString& error){service_status(ImageService,error);append(error);};
    const QDir root(directory);
    QFile report(root.filePath("evidence.json"));
    if(!report.open(QIODevice::ReadOnly)||report.size()>8*1024*1024){fail("Heatmap evidence unavailable");return;}
    const auto e=json(report.readAll());
    if(!e.value("complete").toBool()||!analysis_review::digest(expected)||e.value("source_sha256").toString()!=expected||
        !e.value("review_only").toBool()||e.value("mutation_authorized").toBool(true)||
        e.value("decode_policy").toString()!="native_appcontainer_rgb8"){
        fail("Heatmap evidence identity invalid");return;
    }
    QList<QJsonObject> records;QStringList names;
    const auto quality=e.value("quality").toObject();
    for(auto it=quality.begin();it!=quality.end();++it){
        const auto row=it.value().toObject();const auto name=row.value("overlay").toString();
        const auto sha=row.value("overlay_sha256").toString();
        if(!QRegularExpression("^[a-zA-Z0-9_-]+\\.png$").match(name).hasMatch()||
            !analysis_review::digest(sha)){fail("Invalid heatmap record");return;}
        const auto file=root.filePath(name);
        if(QFileInfo(file).isSymLink()||evidence_hash(file)!=sha){fail("Heatmap overlay verification failed");return;}
        QImageReader reader(file,"png");const auto size=reader.size();
        if(!size.isValid()||size.width()>1280||size.height()>1280){fail("Invalid heatmap geometry");return;}
        records.append(row);names.append(analysis_review::label(it.key()));
    }
    if(records.isEmpty()){fail("No verified heatmap overlays");return;}
    auto& view=services_[ImageService];
    while(view.results->count()){auto* old=view.results->widget(0);view.results->removeTab(0);delete old;}
    auto* panel=new QWidget;auto* layout=new QVBoxLayout(panel);layout->setContentsMargins(0,0,0,0);layout->setSpacing(6);
    auto* tools=new QHBoxLayout;
    auto* choose=new QComboBox;choose->setObjectName("imageHeatmapLayer");choose->addItems(names);tools->addWidget(choose);
    auto* note=new QLabel;note->setTextFormat(Qt::PlainText);note->setWordWrap(true);tools->addWidget(note,1);
    layout->addLayout(tools);
    auto* picture=new EvidenceCanvas;picture->setObjectName("imageHeatmapPreview");layout->addWidget(picture,1);
    auto* legend=new QLabel("Low (blue) · High (red) · Gray (unsupported)");legend->setWordWrap(true);layout->addWidget(legend);
    const auto load=[this,root,records,picture,note](int i){
        if(i<0||i>=records.size())return;
        const auto row=records[i];const auto file=root.filePath(row.value("overlay").toString());
        if(QFileInfo(file).isSymLink()||evidence_hash(file)!=row.value("overlay_sha256").toString()){
            picture->clear();note->setText("Overlay changed");service_status(ImageService,"Heatmap overlay changed");return;}
        QImageReader reader(file,"png");const auto size=reader.size();
        if(!size.isValid()||size.width()>1280||size.height()>1280){picture->clear();service_status(ImageService,"Invalid overlay size");return;}
        const auto image=reader.read();
        if(image.isNull()){picture->clear();service_status(ImageService,"Cannot load heatmap overlay");return;}
        picture->set_image(image);
        const auto limits=row.value("display_limits").toArray();
        const auto range=limits.size()==2?QString(" [%1, %2]").arg(limits[0].toDouble()).arg(limits[1].toDouble()):QString{};
        note->setText(row.value("meaning").toString()+" | "+row.value("units").toString()+range+
            QString(" | Valid cells: %1/%2").arg(row.value("valid_cells").toInt()).arg(row.value("total_cells").toInt()));
        service_status(ImageService,"Completed");
    };
    connect(choose,qOverload<int>(&QComboBox::currentIndexChanged),panel,load);
    view.results->addTab(panel,"Heatmaps");view.summary->setText("Verified spatial quality evidence");load(0);
}

void Window::show_spectral_report(const QString& directory,const QString& expected){
    QFile input(QDir(directory).filePath("preview.json"));
    if(!input.open(QIODevice::ReadOnly)||input.size()>2*1024*1024){service_status(AudioService,"Spectral evidence unavailable");return;}
    const auto spectralEvidence=json(input.readAll());
    const auto wave=spectralEvidence.value("waveform").toArray(),spec=spectralEvidence.value("spectrogram").toArray();
    const int rate=spectralEvidence.value("rate").toInt(),channels=spectralEvidence.value("channels").toInt();
    const auto frames=spectralEvidence.value("frames").toInteger();
    if(!spectralEvidence.value("complete").toBool()||!spectralEvidence.value("review_only").toBool()||spectralEvidence.value("mutation_authorized").toBool(true)||
        spectralEvidence.value("source_sha256").toString()!=expected||!analysis_review::digest(expected)||rate<8000||rate>96000||
        channels<1||channels>2||frames<rate||frames>qint64(120)*rate||wave.isEmpty()||wave.size()>512||spec.size()!=128){
        service_status(AudioService,"Invalid spectral evidence");return;
    }
    for(const auto v:wave){const auto row=v.toArray();if(row.size()!=2||!row[0].isDouble()||!row[1].isDouble()||
        row[0].toDouble()<-1.01||row[1].toDouble()>1.01||row[0].toDouble()>row[1].toDouble()){
        service_status(AudioService,"Invalid waveform");return;}}
    for(const auto v:spec){const auto row=v.toArray();if(row.size()!=64){service_status(AudioService,"Invalid spectrum");return;}
        for(const auto x:row)if(!x.isDouble()||x.toDouble()<0||x.toDouble()>1){service_status(AudioService,"Invalid spectrum value");return;}}
    QImage plot(960,540,QImage::Format_RGB32);plot.fill(QColor("#20262d"));
    QPainter p(&plot);p.setRenderHint(QPainter::Antialiasing);
    const QRect waveform(72,36,850,150),spectrum(72,230,850,246);
    p.setPen(QColor("#cbd5e1"));p.drawText(12,22,"Waveform");p.drawText(12,215,"Spectrogram");
    p.drawLine(waveform.left(),waveform.center().y(),waveform.right(),waveform.center().y());
    p.setPen(QColor("#77d9bf"));
    for(int i=0;i<wave.size();++i){
        const auto row=wave[i].toArray();const int x=waveform.left()+qRound(double(i)*waveform.width()/wave.size());
        p.drawLine(x,waveform.center().y()-qRound(row[0].toDouble()*waveform.height()/2),
            x,waveform.center().y()-qRound(row[1].toDouble()*waveform.height()/2));
    }
    for(int i=0;i<spec.size();++i){
        const auto row=spec[i].toArray();const int x=spectrum.left()+i*spectrum.width()/128,x2=spectrum.left()+(i+1)*spectrum.width()/128;
        for(int j=0;j<64;++j){const double v=row[j].toDouble();
            const int y=spectrum.bottom()-(j+1)*spectrum.height()/64,y2=spectrum.bottom()-j*spectrum.height()/64;
            p.fillRect(x,y,x2-x,y2-y,QColor::fromHsvF(static_cast<float>(.68-.60*v),.85f,static_cast<float>(.12+.88*v)));
        }
    }
    p.setPen(QColor("#cbd5e1"));p.drawText(6,spectrum.top()+12,QString::number(rate/2)+" Hz");p.drawText(6,spectrum.bottom(),"0 Hz");
    for(int i=0;i<=4;++i){const int x=spectrum.left()+i*spectrum.width()/4;
        p.drawText(QRect(x-42,spectrum.bottom()+8,84,22),Qt::AlignCenter,QString::number(double(frames)/rate*i/4,'f',1)+" s");}
    p.drawText(72,523,"Scale: -90 to 0 dB · channel-averaged spectral power");p.end();
    auto& view=services_[AudioService];
    const int firstResult=view.results->count()>0&&view.results->widget(0)->findChild<QPushButton*>("advancedServiceRun")?1:0;
    while(view.results->count()>firstResult){auto* old=view.results->widget(firstResult);view.results->removeTab(firstResult);delete old;}
    auto* panel=new QWidget;auto* layout=new QVBoxLayout(panel);layout->setContentsMargins(0,0,0,0);
    auto* caption=new QLabel(QString("%1 Hz · %2 channels · %3 s").arg(rate).arg(channels).arg(double(frames)/rate,0,'f',2));
    layout->addWidget(caption);auto* canvas=new EvidenceCanvas;canvas->setObjectName("audioSpectralPreview");canvas->set_image(plot);layout->addWidget(canvas,1);
    view.results->addTab(panel,"Spectrum");view.results->setCurrentWidget(panel);service_status(AudioService,"Completed");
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
        const auto suffix=("."+QFileInfo(source).suffix().toLower()).toUtf8();
        const auto* entry=media::find_format({reinterpret_cast<const char8_t*>(suffix.constData()),static_cast<std::size_t>(suffix.size())});
        return entry&&entry->family==media::FormatFamily::video;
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
    const auto source=QFileDialog::getOpenFileName(this,video?"Video quality":"Image quality",path(library_));
    if(source.isEmpty()||is_video(source)!=video)return;
    inspect_native_report(source);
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
        connect(required_control("scanAudioLibrary"),&QPushButton::clicked,this,[this]{scan_audio_library(false);});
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
}


void Window::inspect_image_maps(const QString& selected){
    if(process_.state()!=QProcess::NotRunning||service_active_||scan_active_||scan_worker_)return;
    const auto source=selected.isEmpty()?QFileDialog::getOpenFileName(this,"Choose image",path(library_)):selected;
    if(source.isEmpty())return;
    const QFileInfo input(source);const auto resolved=input.canonicalFilePath();
    select_service(ImageService);auto& view=services_[ImageService];
    view.operation->setCurrentText("Evidence heatmaps");
    view.source->setText(QDir::toNativeSeparators(resolved));
    if(!input.isFile()||input.isSymLink()||resolved.isEmpty()||LibraryDetails::media_kind(resolved)!="image"){
        service_status(ImageService,"Choose a supported local image");return;
    }
    configure_default_runtime();
    const auto bundled=QDir(QCoreApplication::applicationDirPath()).filePath("runtime/python/python.exe");
    const auto privateRuntime=QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath("MediaIntelligence-ImageRuntime/Scripts/python.exe");
    const auto runtime=QFileInfo(bundled).isFile()?bundled:QFileInfo(privateRuntime).isFile()?privateRuntime:semantic_runtime();
    const auto script=QDir(path(repo_)).filePath("intelligence/image_forensics/image_evidence_maps.py");
    const auto cli=exe("media_cli"),worker=exe("media_bmp_worker");
    if(runtime.isEmpty()||!QFileInfo(script).isFile()||!QFileInfo(cli).isFile()||!QFileInfo(worker).isFile()){
        service_status(ImageService,"Image analysis runtime incomplete; use the qualified desktop package");return;
    }
    while(view.results->count()){auto* old=view.results->widget(0);view.results->removeTab(0);delete old;}
    view.summary->setText("Analyzing image");
    const auto originalSize=input.size();const auto originalModified=input.lastModified();
    service_workspace(ImageService,input.absolutePath(),[this,resolved,runtime,script,cli,worker,originalSize,originalModified]{
        const auto ws=QFileInfo(path(workspace_)).canonicalFilePath();
        const auto out=QDir(ws).filePath("image-evidence-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QStringList args{script,"--source",resolved,"--output",out,"--desktop-native",
            "--native-cli",cli,"--native-worker",worker,"--native-workspace",ws};
        service_start(ImageService,runtime,args,[this,resolved,out,originalSize,originalModified](const QByteArray& raw){
            const auto e=json(raw);const QFileInfo current(resolved);const auto sha=e.value("source_sha256").toString();
            if(!e.value("complete").toBool()||!analysis_review::digest(sha)||
                QFileInfo(e.value("output").toString()).canonicalFilePath()!=QFileInfo(out).canonicalFilePath()||
                !current.isFile()||current.size()!=originalSize||current.lastModified()!=originalModified){
                service_status(ImageService,"Invalid heatmap evidence or source changed");return;
            }
            show_image_maps(out,sha);
        });
    });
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

void Window::scan_audio_library(bool advanced){
    if(process_.state()!=QProcess::NotRunning||!review_runtime())return;
    const auto runtime=worker_args("audio.mp4");
    if(runtime.size()!=6)return;
    QStringList options{"--complex-edits"};
    if(advanced){
        bool ok=false;
        const auto reuse=QMessageBox::question(this,"Incremental audio review","Reuse a verified completed audio review database?",
            QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel,QMessageBox::No);
        if(reuse==QMessageBox::Cancel)return;
        if(reuse==QMessageBox::Yes){
            const auto prior=QFileDialog::getOpenFileName(this,"Trusted prior audio database",{},"SQLite (*.sqlite)");
            if(prior.isEmpty())return;
            const auto digest=QInputDialog::getText(this,"Prior audio database","Expected SHA-256",QLineEdit::Normal,{},&ok);
            if(!ok||!analysis_review::digest(digest)||evidence_hash(prior,8ll*1024*1024*1024)!=digest){
                append("Prior audio database identity mismatch");return;
            }
            options<<"--reuse-from"<<prior<<"--reuse-sha256"<<digest;
        }
        const auto poly=QMessageBox::question(this,"Polyphonic index","Also build the trusted PCM WAV polyphonic evidence index?",
            QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel,QMessageBox::No);
        if(poly==QMessageBox::Cancel)return;
        if(poly==QMessageBox::Yes)options<<"--trusted-polyphonic-pcm";
    }
    const auto out=QFileDialog::getSaveFileName(this,"New audio review database",{},"SQLite (*.sqlite)");
    if(out.isEmpty()||QFileInfo::exists(out))return;
    const QStringList args{QDir(path(repo_)).filePath("intelligence/audio_intelligence/scale_audio_review.py"),
        "--cli",exe("media_cli"),"--worker",runtime[2],"--worker-sha256",runtime[4],
        "--workspace",path(workspace_),"--library",path(library_),"--output",out};
    start(path(python_),args+options,[this,out](const QByteArray& bytes){
        const auto e=json(bytes);
        if(e.value("complete").toBool()&&e.value("review_only").toBool()&&!e.value("mutation_authorized").toBool(true))show_audio_database(out);
        else append("Audio review report incomplete or invalid");
    });
}

void Window::inspect_native_audio_library(){
    if(process_.state()!=QProcess::NotRunning||workspace_->text().trimmed().isEmpty()||library_->text().trimmed().isEmpty())return;
    bool ok=false;
    const auto mode=QInputDialog::getItem(this,"Native audio library review","Source family",
        {"Audio files","Audio and supported video soundtracks"},0,false,&ok);
    if(!ok)return;
    auto args=worker_args("audio.mp4");
    if(args.size()!=6)return;
    args[0]=mode=="Audio files"?"audio-library-review-appcontainer":"audio-library-with-video-appcontainer";
    args[5]=path(library_);
    start(exe("media_cli"),args,[this](const QByteArray& bytes){
        const auto e=json(bytes);
        if(!e.value("review_only").toBool()||e.value("mutation_authorized").toBool(true)||
            !e.value("complete").isBool()||!e.value("files").isArray()||!e.value("pairs").isArray()){
            append("Invalid native audio library evidence");return;
        }
        analysis_review::show(this,"Native audio library review",e);
    });
}
