#include "../shell/main_window.hpp"
#include <stdexcept>
#include "../analysis_review.hpp"
#include <QStandardPaths>
#include <QSettings>
#include <QStorageInfo>
#include <QDesktopServices>
#include <QUrl>
#include <QPainter>
#include <limits>
#include <cmath>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

void Window::bind_library_actions(){
        connect(required_control("openReview"),&QPushButton::clicked,this,[this]{
            open_current_review();
        });
        connect(required_control("comparePreviews"),&QPushButton::clicked,this,[this]{
            select_service(CompareService);sync_service_input(CompareService);
        });
        connect(required_control("selectedQuality"),&QPushButton::clicked,this,[this]{
            const auto* item=groups_->currentItem();if(!item)return;
            const auto source=item->data(0,Qt::UserRole).toString();
            const auto medium=LibraryDetails::media_kind(source);
            if(medium=="image"){
                const QFileInfo info(source);
                if(!info.isFile()||info.isSymLink()||!LibraryView::within_root(library_->text(),source)){
                    QMessageBox::warning(this,"Image quality","The selected image is no longer available in Library.");return;
                }
                pages_->setCurrentIndex(6);library_view_->select_file(source);return;
            }
            const int kind=medium=="video"?VideoService:AudioService;
            select_service(kind);sync_service_input(kind);services_[kind].source->setText(source);service_run(kind);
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


void Window::configure_default_runtime(){
    const QDir application(QCoreApplication::applicationDirPath());
    if(bin_->text().trimmed().isEmpty())bin_->setText(application.absolutePath());
    if(python_->text().trimmed().isEmpty())python_->setText(semantic_runtime());
    if(repo_->text().trimmed().isEmpty()){
        const auto script=semantic_script();
        if(!script.isEmpty()){
            QDir root(QFileInfo(script).absolutePath());
            if(root.cdUp()&&root.cdUp())repo_->setText(root.absolutePath());
        }
    }
    if(model_->text().trimmed().isEmpty()&&sha_->text().trimmed().isEmpty()){
        const auto model=application.filePath("models/similarity/mobilenet_v3_large.onnx");
        QFile receipt(application.filePath("models/similarity/manifest.json"));
        if(QFileInfo(model).isFile()&&receipt.open(QIODevice::ReadOnly)&&receipt.size()<=65536){
            const auto record=json(receipt.readAll());
            const auto sha=record.value("sha256").toString();
            const auto dimensions=record.value("dimensions").toInt();
            if(record.value("schema").toInt()==1&&record.value("native_verified").toBool()&&
                record.value("model").toString()=="mobilenet_v3_large.onnx"&&dimensions==960&&analysis_review::digest(sha)){
                model_->setText(model);sha_->setText(sha);model_dimensions_->setCurrentText("960");
            }
        }
    }
    update_semantic_settings();
}

QString Window::scan_root()const{
    return scan_active_?scan_source_:QFileInfo(path(library_)).canonicalFilePath();
}
namespace {
void clear_scan_layout(QLayout* layout){
    while(auto* item=layout->takeAt(0)){
        if(auto* widget=item->widget())delete widget;
        if(auto* child=item->layout())clear_scan_layout(child);
        delete item;
    }
}
QString scan_number(const QJsonValue& value){
    return value.isDouble()?QLocale().toString(value.toInteger()):QString("—");
}
QString scan_size(const QJsonValue& value){
    return value.isDouble()?QLocale().formattedDataSize(value.toInteger(),1):QString("—");
}
QString scan_filename(const QString& name){return QFileInfo(name).fileName();}
bool scan_relative_path(const QString& path){return !path.isEmpty()&&!QDir::isAbsolutePath(path)&&!path.contains('\\')&&!path.contains(':')&&!path.split('/').contains("..")&&QDir::cleanPath(path)!=".";}

QJsonObject scan_sql_preview(QJsonObject result,const QString& database,bool semantic,qint64 offset=0,const QString& category={}){
    const auto connection="scan-preview-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonArray rows;QString error;qint64 total=0;
    {
        auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
        db.setConnectOptions("QSQLITE_OPEN_READONLY");db.setDatabaseName(database);
        if(!db.open())error=db.lastError().text();
        else{
            QSqlQuery query(db);
            if(!query.exec("SELECT value FROM metadata WHERE key='status'")||!query.next()||query.value(0).toString()!="complete")error="Incomplete result database";
            else if(!query.exec("SELECT value FROM metadata WHERE key='library'")||!query.next()||
                QFileInfo(query.value(0).toString()).canonicalFilePath()!=QFileInfo(result.value("library").toString()).canonicalFilePath())error="Result source mismatch";
            else if(semantic){
                QSqlQuery metadata(db);QHash<QString,QString> values;
                if(!metadata.exec("SELECT key,value FROM metadata LIMIT 32"))error=metadata.lastError().text();
                else while(metadata.next())values.insert(metadata.value(0).toString(),metadata.value(1).toString());
                bool validCount=false;const auto expected=values.value("files").toLongLong(&validCount);
                if(error.isEmpty()&&(values.value("schema")!="1"||values.value("review_only")!="true"||
                    values.value("mutation_authorized")!="false"||values.value("qualified_accuracy")!="false"||
                    !analysis_review::digest(values.value("model_sha256"))||!validCount||expected!=result.value("files").toInteger(-1)))
                    error="Invalid classification metadata";
                if(error.isEmpty()){
                    QSqlQuery categories(db);QJsonObject counts;qint64 sum=0;
                    const QStringList allowed{"People","Nature","City","Animals","Food","Travel","Sports","Documents","Screenshots","Objects","Uncertain","Unsupported","Failed"};
                    if(!categories.exec("SELECT category,count(*) FROM classification GROUP BY category"))error=categories.lastError().text();
                    else while(categories.next()){
                        const auto countedCategory=categories.value(0).toString();const auto count=categories.value(1).toLongLong();
                        if(!allowed.contains(countedCategory)||count<0||count>expected-sum){error="Invalid classification counts";break;}
                        counts.insert(countedCategory,count);sum+=count;
                    }
                    if(error.isEmpty()&&(sum!=expected||counts!=result.value("counts").toObject()))error="Classification coverage mismatch";
                }
            }
            if(error.isEmpty()&&semantic&&!category.isEmpty()&&
                !QStringList{"People","Nature","City","Animals","Food","Travel","Sports","Documents","Screenshots","Objects","Uncertain","Unsupported","Failed"}.contains(category))error="Unknown classification category";
            if(error.isEmpty()&&!(semantic&&!category.isEmpty())&&(!query.exec(semantic?"SELECT count(*) FROM classification":"SELECT count(*) FROM grouped WHERE member<>representative")||!query.next()))
                error=query.lastError().text().isEmpty()?QString("Missing result count"):query.lastError().text();
            if(error.isEmpty()){
                total=semantic&&!category.isEmpty()?result.value("counts").toObject().value(category).toInteger():query.value(0).toLongLong();
                if(total<0||offset<0||(offset>=total&&offset!=0))error="Invalid result page";
                else{
                    query.prepare(semantic?(category.isEmpty()?
                        "SELECT path,media,category,score,sha FROM classification ORDER BY id LIMIT 200 OFFSET ?":
                        "SELECT path,media,category,score,sha FROM classification WHERE category=? ORDER BY id LIMIT 200 OFFSET ?"):
                        "SELECT g.category,g.representative,f.path,k.path,f.sha,k.sha FROM grouped g JOIN file f ON f.id=g.member JOIN file k ON k.id=g.representative WHERE g.member<>g.representative ORDER BY g.category,g.representative,g.member LIMIT 200 OFFSET ?");
                    if(semantic&&!category.isEmpty())query.addBindValue(category);
                    query.addBindValue(offset);
                    if(!query.exec())error=query.lastError().text();
                    else while(query.next()){
                        if(semantic){
                            const auto name=query.value(0).toString(),medium=query.value(1).toString(),theme=query.value(2).toString();
                            const auto score=query.value(3);
                            if(!scan_relative_path(name)||!QStringList{"image","video","audio"}.contains(medium)||
                                !result.value("counts").toObject().contains(theme)||!analysis_review::digest(query.value(4).toString())||
                                (!score.isNull()&&(!std::isfinite(score.toDouble())||score.toDouble()<0||score.toDouble()>1))){error="Invalid classification record";break;}
                            QJsonObject row{{"path",name},{"media",medium},{"category",theme}};
                            if(!score.isNull())row.insert("score",score.toDouble());
                            rows.append(row);
                        }else{
                            const auto matchCategory=query.value(0).toString(),source=query.value(2).toString(),keeper=query.value(3).toString();
                            if(!QStringList{"exact","near","sequence"}.contains(matchCategory)||!scan_relative_path(source)||!scan_relative_path(keeper)||
                                !analysis_review::digest(query.value(4).toString())||!analysis_review::digest(query.value(5).toString())){error="Invalid match record";break;}
                            rows.append(QJsonObject{{"category",matchCategory},{"group",query.value(1).toString()},{"path",source},{"keeper",keeper}});
                        }
                    }
                    if(error.isEmpty()&&rows.size()!=qMin<qint64>(200,total-offset))error="Result page coverage mismatch";
                }
            }
        }
    }
    QSqlDatabase::removeDatabase(connection);
    if(!error.isEmpty())throw std::runtime_error(error.toStdString());
    result.insert("preview",rows);result.insert("row_count",total);result.insert("offset",offset);result.insert("category_filter",category);return result;
}
QJsonObject scan_file_page(QJsonObject report,int kind,qint64 offset){
    const auto total=report.value("row_count").toInteger(-1);
    const auto category=kind==2?report.value("category_filter").toString():QString();
    const auto offsets=category.isEmpty()?report.value("page_offsets").toArray():
        report.value("category_pages").toObject().value(category).toArray();
    if(offset<0||offset%200||offset>=total||offset/200>=offsets.size())throw std::runtime_error("Invalid report page");
    QFile file(report.value("evidence_path").toString());
    if(!file.open(QIODevice::ReadOnly)||file.size()!=report.value("report_bytes").toInteger()||
        QFileInfo(file).lastModified().toMSecsSinceEpoch()!=report.value("report_modified").toInteger())throw std::runtime_error("Report changed; scan again");
    const auto page=offsets.at(static_cast<int>(offset/200)).toObject();
    if(!file.seek(page.value("position").toInteger(-1)))throw std::runtime_error("Unable to seek report");
    const auto limit=qMin<qint64>(200,total-offset);QJsonArray rows;
    QString prior;int group=page.value("group").toInt(1)-1;
    while(rows.size()<limit){
        const auto line=file.readLine(256*1024+1);
        if(!line.endsWith('\n')||line.size()>256*1024)throw std::runtime_error("Invalid report record");
        if(kind==2){
            const auto doc=QJsonDocument::fromJson(line);
            const auto row=doc.object();const auto path=row.value("path").toString(),media=row.value("media").toString();
            if(!doc.isObject()||row.value("kind").toString()!="file"||!scan_relative_path(path)||
                !row.value("review_only").toBool()||row.value("mutation_authorized").toBool(true)||
                !QStringList{"image","video","audio"}.contains(media)||row.value("bytes").toInteger(-1)<0||
                !analysis_review::digest(row.value("sha256").toString()))throw std::runtime_error("Invalid inventory page record");
            if(category.isEmpty()||media==category)rows.append(QJsonObject{{"path",path},{"media",media},{"bytes",row.value("bytes")}});
        }else{
            if(line.size()<68||line.mid(64,2)!="  ")throw std::runtime_error("Invalid duplicate page record");
            const auto sha=QString::fromLatin1(line.left(64));auto name=QString::fromUtf8(line.mid(66));name.chop(1);if(name.endsWith('\r'))name.chop(1);
            if(!analysis_review::digest(sha)||name.isEmpty()||(!prior.isEmpty()&&sha<prior))throw std::runtime_error("Invalid duplicate page group");
            if(sha!=prior){++group;prior=sha;}
            rows.append(QJsonObject{{"sha256",sha},{"path",name},{"group",group}});
        }
    }
    report.insert("preview",rows);report.insert("offset",offset);return report;
}
}
void Window::build_scan(){
    auto* column=create_page(QString(),"scanPage",DesktopGlyph::Scan);
    column->setContentsMargins(14,12,14,10);column->setSpacing(9);
    auto* heading=new QHBoxLayout;heading->setSpacing(8);
    scan_title_=new QLabel;scan_title_->setObjectName("scanHeading");heading->addWidget(scan_title_,1);
    scan_mode_=new QComboBox;scan_mode_->setObjectName("scanSearchMode");scan_mode_->addItems({"Standard","Advanced"});
    scan_mode_->setToolTip("Advanced uses the search strategy configured in Settings.");
    heading->addWidget(scan_mode_);
    scan_start_=new QPushButton("Start scan");scan_start_->setObjectName("scanStart");mark_primary(scan_start_);heading->addWidget(scan_start_);
    scan_cancel_=new QPushButton("Cancel");scan_cancel_->setObjectName("scanCancel");scan_cancel_->hide();heading->addWidget(scan_cancel_);
    connect(scan_cancel_,&QPushButton::clicked,this,[this]{cancel_scan();});
    semantic_cancel_=new QPushButton("Cancel");semantic_cancel_->setObjectName("semanticCancel");semantic_cancel_->hide();heading->addWidget(semantic_cancel_);
    connect(semantic_cancel_,&QPushButton::clicked,this,[this]{cancel_semantic_job();});
    column->addLayout(heading);
    auto* source=new QFrame;source->setObjectName("scanSourceBand");auto* sourceRow=new QHBoxLayout(source);
    sourceRow->setContentsMargins(10,6,10,6);sourceRow->setSpacing(8);
    auto* folderIcon=new QLabel;folderIcon->setPixmap(desktop_icon(DesktopGlyph::Folder,QColor("#771719")).pixmap(17,17));sourceRow->addWidget(folderIcon);
    scan_path_=new QLabel;scan_path_->setTextFormat(Qt::PlainText);scan_path_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    scan_path_->setObjectName("scanSourcePath");sourceRow->addWidget(scan_path_,1);
    auto* scope=new QLabel("Includes subfolders");scope->setObjectName("scanScope");sourceRow->addWidget(scope);column->addWidget(source);
    auto* statusRow=new QHBoxLayout;statusRow->setSpacing(8);
    scan_status_=new QLabel("No scan yet");scan_status_->setObjectName("scanStatus");scan_status_->setTextFormat(Qt::PlainText);scan_status_->setWordWrap(true);statusRow->addWidget(scan_status_,1);
    scan_progress_=new QProgressBar;scan_progress_->setObjectName("scanProgress");scan_progress_->setRange(0,0);scan_progress_->hide();statusRow->addWidget(scan_progress_,1);
    column->addLayout(statusRow);
    scan_metrics_=new QHBoxLayout;scan_metrics_->setSpacing(8);column->addLayout(scan_metrics_);
    auto* resultArea=new QHBoxLayout;resultArea->setSpacing(9);
    scan_distribution_panel_=new QFrame;scan_distribution_panel_->setObjectName("scanPanel");scan_distribution_panel_->setMaximumWidth(320);
    scan_distribution_=new QVBoxLayout(scan_distribution_panel_);scan_distribution_->setContentsMargins(12,10,12,10);scan_distribution_->setSpacing(7);
    resultArea->addWidget(scan_distribution_panel_,1);
    auto* resultPanel=new QFrame;resultPanel->setObjectName("scanPanel");auto* resultColumn=new QVBoxLayout(resultPanel);
    resultColumn->setContentsMargins(10,9,10,8);resultColumn->setSpacing(7);
    auto* resultHeader=new QHBoxLayout;
    scan_result_heading_=new QLabel;scan_result_heading_->setObjectName("scanSectionHeading");resultHeader->addWidget(scan_result_heading_,1);
    scan_category_=new QComboBox;scan_category_->setObjectName("scanCategory");scan_category_->setAccessibleName("Result category");
    scan_category_->hide();resultHeader->addWidget(scan_category_);
    connect(scan_category_,&QComboBox::currentIndexChanged,this,[this](int){
        if(scan_category_&&scan_category_->isVisible())change_scan_category(scan_category_->currentData().toString());
    });
    scan_results_=new QPushButton("Open review");scan_results_->setObjectName("scanViewResults");resultHeader->addWidget(scan_results_);
    scan_export_=new QPushButton("Report folder");scan_export_->setObjectName("scanReportFolder");resultHeader->addWidget(scan_export_);
    resultColumn->addLayout(resultHeader);
    scan_evidence_=new QTreeWidget;scan_evidence_->setObjectName("scanEvidence");scan_evidence_->setRootIsDecorated(false);
    scan_evidence_->setEditTriggers(QAbstractItemView::NoEditTriggers);scan_evidence_->setUniformRowHeights(true);scan_evidence_->setAlternatingRowColors(true);
    scan_evidence_->setSelectionBehavior(QAbstractItemView::SelectRows);scan_evidence_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    resultColumn->addWidget(scan_evidence_,1);
    auto* footer=new QHBoxLayout;scan_result_caption_=new QLabel;scan_result_caption_->setObjectName("scanResultCaption");scan_result_caption_->setTextFormat(Qt::PlainText);scan_result_caption_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);footer->addWidget(scan_result_caption_,1);
    scan_previous_=new QPushButton("‹");scan_previous_->setObjectName("scanPreviousPage");scan_previous_->setAccessibleName("Previous results page");scan_previous_->setFixedWidth(34);
    scan_next_=new QPushButton("›");scan_next_->setObjectName("scanNextPage");scan_next_->setAccessibleName("Next results page");scan_next_->setFixedWidth(34);
    scan_page_label_=new QLabel;scan_page_label_->setObjectName("scanPageIndicator");footer->addWidget(scan_previous_);footer->addWidget(scan_page_label_);footer->addWidget(scan_next_);resultColumn->addLayout(footer);
    connect(scan_previous_,&QPushButton::clicked,this,[this]{change_scan_page(-1);});connect(scan_next_,&QPushButton::clicked,this,[this]{change_scan_page(1);});
    resultArea->addWidget(resultPanel,3);column->addLayout(resultArea,1);
    connect(scan_start_,&QPushButton::clicked,this,[this]{begin_scan();});
    connect(scan_results_,&QPushButton::clicked,this,[this]{
        if(scan_active_||scan_database_.isEmpty()||scan_kind_!=1)return;
        database_=scan_database_;review_root_=scan_result_source_;page_offset_=0;load_groups();pages_->setCurrentIndex(1);
    });
    connect(scan_export_,&QPushButton::clicked,this,[this]{
        const auto report=scan_reports_[scan_kind_];const auto file=report.value("evidence_path").toString(report.value("database").toString());
        if(!scan_active_&&QFileInfo(file).isFile())QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(file).absolutePath()));
    });
    select_scan_kind(0);
}
void Window::render_scan_report(){
    if(!scan_metrics_||!scan_distribution_||!scan_evidence_)return;
    const auto report=scan_reports_[scan_kind_];const bool ready=!report.isEmpty();
    clear_scan_layout(scan_metrics_);clear_scan_layout(scan_distribution_);
    const auto metric=[this](const QString& label,const QString& value){
        auto* frame=new QFrame;frame->setObjectName("scanMetric");auto* layout=new QVBoxLayout(frame);layout->setContentsMargins(12,8,12,8);layout->setSpacing(2);
        auto* title=new QLabel(label);title->setObjectName("scanMetricLabel");layout->addWidget(title);
        auto* number=new QLabel(value);number->setObjectName("scanMetricValue");number->setTextFormat(Qt::PlainText);layout->addWidget(number);
        scan_metrics_->addWidget(frame,1);
    };
    const auto section=[this](const QString& title){auto* label=new QLabel(title);label->setObjectName("scanSectionHeading");scan_distribution_->addWidget(label);};
    const auto bar=[this](const QString& title,qint64 count,qint64 total){
        auto* row=new QHBoxLayout;auto* label=new QLabel(title);label->setTextFormat(Qt::PlainText);label->setMinimumWidth(76);row->addWidget(label);
        auto* progress=new QProgressBar;progress->setObjectName("scanDistributionBar");progress->setTextVisible(false);progress->setRange(0,1000);
        progress->setValue(total>0?qBound(0,qRound(1000.0*static_cast<double>(count)/static_cast<double>(total)),1000):0);
        row->addWidget(progress,1);auto* amount=new QLabel(QLocale().toString(count));amount->setAlignment(Qt::AlignRight|Qt::AlignVCenter);amount->setMinimumWidth(38);row->addWidget(amount);scan_distribution_->addLayout(row);
    };
    const auto number=[&](const char* key){return scan_number(report.value(QLatin1String(key)));};
    const auto n=[&](const char* key){return report.value(QLatin1String(key)).toInteger();};
    const auto countText=[ready](qint64 value){return ready?QLocale().toString(value):QString("—");};
    const auto preview=report.value("preview").toArray();
    {
        const QSignalBlocker block(scan_category_);
        scan_category_->clear();scan_category_->addItem("All categories",QString());
        if(scan_kind_==2){
            for(const auto& pair:{qMakePair("Images","image"),qMakePair("Videos","video"),qMakePair("Audio","audio")})
                scan_category_->addItem(QString("%1 (%2)").arg(pair.first,QLocale().toString(n(pair.second))),pair.second);
        }else if(scan_kind_==3){
            const auto counts=report.value("counts").toObject();
            for(const auto& category:{"People","Nature","City","Animals","Food","Travel","Sports","Documents","Screenshots","Objects","Uncertain","Unsupported","Failed"})
                scan_category_->addItem(QString("%1 (%2)").arg(category,QLocale().toString(counts.value(category).toInteger())),category);
        }
        scan_category_->setCurrentIndex(qMax(0,scan_category_->findData(report.value("category_filter").toString())));
        scan_category_->setVisible(ready&&(scan_kind_==2||scan_kind_==3));
    }
    scan_evidence_->clear();scan_evidence_->setColumnCount(4);
    QStringList headers;QString caption;
    if(scan_kind_==0){
        metric("Duplicate groups",number("groups"));metric("Matching files",number("members"));
        metric("Additional copies",countText(n("members")-n("groups")));
        section("Duplicate summary");bar("Groups",n("groups"),n("members"));bar("Additional copies",n("members")-n("groups"),n("members"));
        scan_result_heading_->setText("Duplicate files");headers={"Group","File","Location"};
        QString last;int group=0;
        for(const auto& item:preview){const auto row=item.toObject();const auto sha=row.value("sha256").toString();if(sha!=last){last=sha;++group;}
            const auto path=row.value("path").toString();auto* entry=new QTreeWidgetItem(scan_evidence_,{QString::number(row.value("group").toInt(group)),scan_filename(path),QDir::toNativeSeparators(path)});entry->setToolTip(2,path);}
        caption=ready?QString("%1 of %2 matching files · full report on disk").arg(preview.size()).arg(n("members")):QString();
    }else if(scan_kind_==1){
        metric("Media scanned",number("files"));metric("Similar groups",number("review_groups"));metric("Exact groups",number("exact_groups"));metric("Matched pairs",number("edges"));
        section("Match groups");const auto total=n("review_groups")+n("exact_groups")+n("sequence_review_groups");
        bar("Similar",n("review_groups"),total);bar("Exact",n("exact_groups"),total);bar("Sequences",n("sequence_review_groups"),total);
        scan_result_heading_->setText("Match preview");headers={"Group type","Group","File","Reference"};
        for(const auto& item:preview){const auto row=item.toObject();const auto path=row.value("path").toString(),keeper=row.value("keeper").toString();
            const auto type=row.value("category").toString();auto* entry=new QTreeWidgetItem(scan_evidence_,{type=="near"?QString("Similar"):type=="exact"?QString("Exact"):QString("Sequence"),row.value("group").toString(),scan_filename(path),scan_filename(keeper)});
            entry->setToolTip(2,path);entry->setToolTip(3,keeper);}
        caption=ready?QString("%1 preview rows · Open review for complete match groups").arg(preview.size()):QString();
    }else if(scan_kind_==2){
        metric("Media files",number("files"));metric("Images",number("images"));metric("Videos",number("videos"));metric("Audio",number("audio"));metric("Logical size",scan_size(report.value("logical_bytes")));
        section("Media composition");bar("Images",n("images"),n("files"));bar("Videos",n("videos"),n("files"));bar("Audio",n("audio"),n("files"));
        const auto formats=report.value("formats").toArray();if(!formats.isEmpty()){section("Leading formats");for(const auto& value:formats){const auto f=value.toObject();bar(f.value("name").toString(),f.value("count").toInteger(),n("files"));}}
        scan_result_heading_->setText("Media inventory");headers={"File","Type","Size","Location"};
        for(const auto& item:preview){const auto row=item.toObject();const auto path=row.value("path").toString(),type=row.value("media").toString();
            auto* entry=new QTreeWidgetItem(scan_evidence_,{scan_filename(path),type=="image"?QString("Image"):type=="video"?QString("Video"):QString("Audio"),scan_size(row.value("bytes")),QDir::toNativeSeparators(path)});entry->setToolTip(3,path);}
        caption=ready?QString("%1 of %2 files · full inventory on disk").arg(preview.size()).arg(n("files")):QString();
    }else{
        const auto counts=report.value("counts").toObject();const auto uncertain=counts.value("Uncertain").toInteger(),unsupported=counts.value("Unsupported").toInteger(),failed=counts.value("Failed").toInteger();
        metric("Media scanned",number("files"));metric("Classified",countText(n("files")-uncertain-unsupported-failed));metric("Uncertain",countText(uncertain));metric("Not classified",countText(unsupported+failed));
        section("Visual themes");QList<QPair<QString,qint64>> themes;
        for(auto it=counts.begin();it!=counts.end();++it)if(it.key()!="Uncertain"&&it.key()!="Unsupported"&&it.key()!="Failed")themes.append({it.key(),it.value().toInteger()});
        std::sort(themes.begin(),themes.end(),[](const auto& x,const auto& y){return x.second>y.second||(x.second==y.second&&x.first<y.first);});
        for(int i=0;i<qMin<qsizetype>(6,themes.size());++i)bar(themes[i].first,themes[i].second,n("files"));
        if(ready){bar("Uncertain",uncertain,n("files"));bar("Audio / unsupported",unsupported,n("files"));bar("Failed",failed,n("files"));}
        scan_result_heading_->setText("Classification preview");headers={"File","Media","Theme","Model score"};
        for(const auto& item:preview){const auto row=item.toObject();const auto path=row.value("path").toString();const auto score=row.value("score");
            auto* entry=new QTreeWidgetItem(scan_evidence_,{scan_filename(path),row.value("media").toString(),row.value("category").toString(),score.isDouble()?QString::number(score.toDouble()*100.0,'f',1)+"%":QString("—")});entry->setToolTip(0,path);}
        caption=ready?QString("%1 of %2 files · relative scores; video representative frame only").arg(preview.size()).arg(n("files")):QString();
    }
    scan_distribution_->addStretch(1);
    scan_evidence_->setColumnCount(static_cast<int>(headers.size()));scan_evidence_->setHeaderLabels(headers);
    for(int i=0;i<headers.size();++i)scan_evidence_->header()->setSectionResizeMode(i,i==headers.size()-1?QHeaderView::Stretch:QHeaderView::ResizeToContents);
    const auto offset=report.value("offset").toInteger(),total=report.value("row_count").toInteger();
    if(ready){caption=QString("%1–%2 of %3").arg(total?offset+1:0).arg(offset+preview.size()).arg(total);if(scan_kind_==3){
        caption+=" · Relative model scores";const auto device=report.value("device").toString();const auto seconds=report.value("timings").toObject().value("total_seconds");
        if(!device.isEmpty())caption+=" · "+device.toUpper();if(seconds.isDouble())caption+=QString(" · %1 s").arg(seconds.toDouble(),0,'f',1);
    }}
    scan_result_caption_->setText(caption);scan_result_caption_->setVisible(!caption.isEmpty());
    const auto reportSource=report.value("library").toString();
    scan_result_heading_->setToolTip(reportSource);
    if(ready){scan_result_caption_->setText(caption+" · "+QDir::toNativeSeparators(reportSource));scan_result_caption_->setToolTip(scan_result_caption_->text());}
    scan_page_label_->setText(ready?QString("%1 / %2").arg(offset/200+1).arg(qMax<qint64>(1,(total+199)/200)):QString());
    scan_previous_->setVisible(ready);scan_next_->setVisible(ready);scan_page_label_->setVisible(ready);
    scan_distribution_panel_->setVisible(ready);
    scan_results_->setVisible(scan_kind_==1);
    scan_export_->setVisible(ready);
}
void Window::change_scan_page(int delta){
    if(scan_active_||scan_worker_||process_.state()!=QProcess::NotRunning||delta==0)return;
    const int kind=scan_kind_;const auto report=scan_reports_[kind];const auto next=report.value("offset").toInteger()+200ll*delta;
    if(next<0||next>=report.value("row_count").toInteger())return;
    auto result=std::make_shared<QJsonObject>();auto error=std::make_shared<QString>();
    auto* worker=QThread::create([kind,report,next,result,error]{
        try{*result=(kind==0||kind==2)?scan_file_page(report,kind,next):scan_sql_preview(report,report.value("database").toString(),kind==3,next,report.value("category_filter").toString());}
        catch(const std::exception& exc){*error=QString::fromUtf8(exc.what());}catch(...){*error="Unable to load result page";}
    });
    scan_worker_=worker;refresh_scan_controls();
    connect(worker,&QThread::finished,this,[this,worker,kind,result,error]{
        scan_worker_=nullptr;worker->deleteLater();
        if(error->isEmpty()&&!result->isEmpty()){scan_reports_[kind]=*result;if(scan_kind_==kind)render_scan_report();}
        else if(scan_kind_==kind)scan_status_->setText(*error);
        refresh_scan_controls();
        complete_scan_close();
    });
    worker->start();
}
void Window::change_scan_category(const QString& category){
    if(scan_active_||scan_worker_||process_.state()!=QProcess::NotRunning||
        (scan_kind_!=2&&scan_kind_!=3))return;
    const int kind=scan_kind_;const auto report=scan_reports_[kind];
    if(report.isEmpty()||report.value("category_filter").toString()==category)return;
    if(kind==2&&!category.isEmpty()&&!QStringList{"image","video","audio"}.contains(category))return;
    auto result=std::make_shared<QJsonObject>();auto error=std::make_shared<QString>();
    auto* worker=QThread::create([kind,report,category,result,error]{
        try{
            if(kind==3)*result=scan_sql_preview(report,report.value("database").toString(),true,0,category);
            else{
                auto selected=report;
                selected.insert("category_filter",category);
                selected.insert("row_count",category.isEmpty()?report.value("files"):report.value(category=="image"?"images":category=="video"?"videos":"audio"));
                selected.insert("offset",0);
                if(selected.value("row_count").toInteger()>0)*result=scan_file_page(selected,kind,0);
                else{selected.insert("preview",QJsonArray());*result=selected;}
            }
        }catch(const std::exception& exc){*error=QString::fromUtf8(exc.what());}
        catch(...){*error="Unable to load category";}
    });
    scan_worker_=worker;refresh_scan_controls();scan_category_->setEnabled(false);
    connect(worker,&QThread::finished,this,[this,worker,kind,result,error]{
        scan_worker_=nullptr;worker->deleteLater();
        if(error->isEmpty()&&!result->isEmpty()){scan_reports_[kind]=*result;if(scan_kind_==kind)render_scan_report();}
        else if(scan_kind_==kind){scan_status_->setText(*error);render_scan_report();}
        refresh_scan_controls();
        complete_scan_close();
    });
    worker->start();
}
void Window::scan_problem(const QString& title,const QString& message){
    if(scan_active_){append(title+": "+message);finish_scan(message);}
    else QMessageBox::warning(this,title,message);
}
void Window::update_scan_path(){
    if(!library_view_)return;
    const auto current=library_view_->current_directory();
    if(current.isEmpty())use_current_path_=false;
    auto* sidebar=findChild<QListWidget*>("folderNavigation");
    auto* scopeWidget=sidebar&&sidebar->count()>0?sidebar->itemWidget(sidebar->item(sidebar->count()-1)):nullptr;
    if(auto* label=scopeWidget?scopeWidget->findChild<QLabel*>("libraryScopePath"):nullptr){
        label->setText(label->fontMetrics().elidedText(QDir::toNativeSeparators(current),Qt::ElideMiddle,170));label->setToolTip(current);
    }
    if(auto* toggle=scopeWidget?scopeWidget->findChild<QPushButton*>("libraryUseCurrentPath"):nullptr){
        const QSignalBlocker block(toggle);toggle->setChecked(use_current_path_);toggle->setEnabled(!current.isEmpty());
        QPixmap mark(32,18);mark.fill(Qt::transparent);QPainter painter(&mark);painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);painter.setBrush(use_current_path_?QColor("#771719"):QColor("#c9c3c3"));painter.drawRoundedRect(QRectF(1,2,30,14),7,7);
        painter.setBrush(Qt::white);painter.drawEllipse(QRectF(use_current_path_?17:3,3,12,12));painter.end();toggle->setIcon(QIcon(mark));
    }
    if(scan_path_){
        const auto source=scan_active_?scan_source_:scan_kind_==3&&semantic_running_?semantic_source_:current;
        scan_path_->setText(source.isEmpty()?QString("No Library path selected"):QDir::toNativeSeparators(source));
        scan_path_->setToolTip(source);
    }
    refresh_scan_controls();
}
void Window::refresh_scan_controls(){
    if(!scan_start_)return;
    scan_cancel_->setVisible(scan_active_&&!scan_cancel_requested_);
    semantic_cancel_->setVisible(scan_kind_==3&&semantic_running_);semantic_cancel_->setEnabled(semantic_running_&&!semantic_cancel_requested_);
    scan_start_->setEnabled(!semantic_running_&&!scan_active_&&!scan_worker_&&process_.state()==QProcess::NotRunning&&use_current_path_&&library_view_&&!library_view_->current_directory().isEmpty());
    scan_mode_->setEnabled(!scan_active_&&scan_kind_==1);
    scan_results_->setEnabled(!scan_active_&&!scan_database_.isEmpty()&&scan_kind_==1);
    scan_export_->setEnabled(!scan_active_&&!scan_reports_[scan_kind_].isEmpty());
    const auto report=scan_reports_[scan_kind_];const auto offset=report.value("offset").toInteger(),total=report.value("row_count").toInteger();
    scan_previous_->setEnabled(!scan_active_&&!scan_worker_&&offset>0);
    scan_next_->setEnabled(!scan_active_&&!scan_worker_&&offset+200<total);
    if(scan_category_)scan_category_->setEnabled(!scan_active_&&!scan_worker_);
}
void Window::select_scan_kind(int kind){
    if(kind<0||kind>=4)return;
    if(scan_active_){
        if(auto* sidebar=findChild<QListWidget*>("folderNavigation")){const QSignalBlocker blocker(sidebar);sidebar->setCurrentRow(scan_kind_);}
        return;
    }
    static const QStringList names{"Exact Duplicates","Similar Media","Media Inventory","Semantic Classification"};
    scan_kind_=kind;scan_title_->setText(names[kind]);
    const auto report=scan_reports_[kind];scan_database_=report.value("database").toString();scan_result_source_=report.value("library").toString();
    scan_status_->setText(report.isEmpty()?QString("No scan yet"):QString("Completed"));render_scan_report();
    scan_mode_->setVisible(kind==1);
    if(kind==3&&!semantic_status_.isEmpty()&&report.isEmpty())scan_status_->setText(semantic_status_);
    scan_progress_->setVisible(kind==3&&semantic_running_);
    update_semantic_activity();update_scan_path();
}
void Window::begin_scan(){
    if(semantic_running_||scan_active_||scan_worker_||process_.state()!=QProcess::NotRunning||!use_current_path_||!library_view_)return;
    const auto current=library_view_->current_directory();
    if(current.isEmpty()||!QFileInfo(current).isDir())return;
    scan_cancel_requested_=false;scan_partial_file_.clear();
    scan_source_=current;scan_result_source_=current;scan_database_.clear();scan_reports_[scan_kind_]=QJsonObject();render_scan_report();
    scan_active_=true;scan_status_->setText("Preparing");scan_progress_->setRange(0,0);scan_progress_->show();
    if(scan_kind_!=3)if(auto* ribbon=findChild<QFrame*>("commandRibbon")){
        for(auto* button:ribbon->findChildren<QToolButton*>()){
            const auto name=button->objectName();
            if(!name.startsWith("command")||name=="commandHome"||name=="commandLibrary"||name=="commandScan"||!button->isEnabled())continue;
            scan_disabled_commands_.append(button);button->setEnabled(false);
        }
    }
    update_scan_path();
    const auto mode=scan_mode_->currentIndex();
    ensure_scan_environment([this,mode]{
        switch(scan_kind_){
        case 0:inspect_exact_duplicates();break;
        case 1:scan_library(mode==1);break;
        case 2:inspect_read_only_inventory();break;
        case 3:run_semantic_classification();break;
        }
    });
    if(process_.state()==QProcess::NotRunning&&!scan_worker_&&scan_active_)finish_scan("Scan not started");
}
void Window::finish_scan(const QString& status){
    const bool cancelled=scan_cancel_requested_;
    scan_active_=false;
    scan_cancel_requested_=false;
    for(const auto& button:scan_disabled_commands_)if(button)button->setEnabled(true);
    scan_disabled_commands_.clear();
    if(scan_progress_)scan_progress_->hide();
    if(cancelled&&!scan_partial_file_.isEmpty()){
        QStringList pendingFiles{scan_partial_file_};
        if(scan_partial_file_.endsWith(".sqlite"))pendingFiles<<scan_partial_file_+"-journal"<<scan_partial_file_+"-wal"<<scan_partial_file_+"-shm";
        for(const auto& filename:pendingFiles){
            const QFileInfo pending(filename);
            if(pending.isFile()&&!pending.isSymLink()&&pending.absolutePath()==QFileInfo(path(workspace_)).absoluteFilePath())QFile::remove(filename);
        }
    }
    scan_partial_file_.clear();
    if(scan_status_)scan_status_->setText(cancelled?"Cancelled":status);
    update_semantic_activity();
    update_overview_detail();
    update_scan_path();complete_semantic_close();complete_scan_close();
}
void Window::cancel_scan(){
    if(!scan_active_||scan_cancel_requested_)return;
    scan_cancel_requested_=true;
    scan_status_->setText("Cancelling");
    refresh_scan_controls();
#ifdef Q_OS_WIN
    if(scan_job_)TerminateJobObject(static_cast<HANDLE>(scan_job_),125);
#endif
    if(process_.state()!=QProcess::NotRunning)process_.kill();
    else if(!scan_worker_)finish_scan("Cancelled");
}
void Window::complete_scan_close(){
    if(scan_close_pending_&&!scan_active_&&!scan_worker_&&process_.state()==QProcess::NotRunning)
        QTimer::singleShot(0,this,[this]{if(scan_close_pending_)QCoreApplication::quit();});
}
void Window::show_scan_evidence(const QJsonObject& result){
    scan_reports_[scan_kind_]=result;scan_database_=result.value("database").toString();scan_result_source_=result.value("library").toString();
    render_scan_report();finish_scan("Completed");
}
void Window::validate_scan_report(std::function<QJsonObject()> validate){
    auto result=std::make_shared<QJsonObject>();
    auto error=std::make_shared<QString>();
    scan_status_->setText("Verifying evidence");
    auto* worker=QThread::create([validate=std::move(validate),result,error]{
        try{*result=validate();}catch(const std::exception& exc){*error=QString::fromUtf8(exc.what());}
        catch(...){*error="Evidence verification failed";}
    });
    scan_worker_=worker;
    connect(worker,&QThread::finished,this,[this,worker,result,error]{
        scan_worker_=nullptr;worker->deleteLater();
        if(scan_cancel_requested_){finish_scan("Cancelled");return;}
        if(!error->isEmpty()||result->isEmpty()){append(*error);finish_scan("Evidence verification failed");return;}
        show_scan_evidence(*result);
    });
    worker->start();
}

void Window::ensure_scan_environment(std::function<void()> continuation){
    if(process_.state()!=QProcess::NotRunning)return;
    configure_default_runtime();
    if(scan_root().isEmpty()||!QFileInfo(scan_root()).isDir())return;
    if(!QFileInfo(exe("media_cli")).isFile()){
        scan_problem("Scan","The native engine is missing from the application package.");return;
    }
    const auto library=scan_root();
    if(library.isEmpty()){scan_problem("Scan","Library unavailable.");return;}
    if(workspace_->text().trimmed().isEmpty()){
        const auto parent=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        if(parent.isEmpty()||!QDir().mkpath(parent)){
            scan_problem("Scan","Private application storage is unavailable.");return;
        }
        workspace_->setText(QDir(parent).filePath("MediaIntelligence-Workspace"));
    }
    const auto target=QFileInfo(path(workspace_)).absoluteFilePath();
    if(LibraryView::within_root(library,target)||LibraryView::within_root(target,library)||library.compare(target,Qt::CaseInsensitive)==0){
        scan_problem("Scan","The private workspace must be outside the selected media library.");return;
    }
    const auto validate=[this,target,continuation]{
        start(exe("media_cli"),{"workspace-settings",target},[this,continuation](const QByteArray& raw){
            if(!QRegularExpression("^Generation: [0-9]+\\r?\\nWorkers: [0-9]+\\r?\\nGlobal I/O: [0-9]+\\r?\\nPer-volume I/O: [0-9]+\\r?\\nDatabase pages: [0-9]+\\s*$").match(QString::fromUtf8(raw)).hasMatch()){
                scan_problem("Scan","Private workspace validation failed.");return;
            }
            continuation();
        },[this](const QString& error){scan_problem("Scan",error);});
    };
    if(!QFileInfo::exists(target)){
        start(exe("media_cli"),{"workspace-init",target},[validate](const QByteArray&){validate();},
            [this](const QString& error){scan_problem("Scan",error);});
        return;
    }
    if(!QFileInfo(target).isDir()||QFileInfo(target).isSymLink()){
        scan_problem("Scan","Invalid private workspace.");return;
    }
    validate();
}

void Window::inspect_read_only_inventory(){
    if(process_.state()!=QProcess::NotRunning)return;
    const auto root=scan_root();
    const auto workspace=QFileInfo(path(workspace_)).canonicalFilePath();
    if(root.isEmpty()||workspace_->text().trimmed().isEmpty()||
        root.isEmpty()||workspace.isEmpty()||!QFileInfo(root).isDir()||!QFileInfo(workspace).isDir()){
        scan_problem("Read-only inventory","Configure the library and an evidence workspace.");return;
    }
    // Do not create inventory reports inside the source library.
    if(LibraryView::within_root(root,workspace)||root.compare(workspace,Qt::CaseInsensitive)==0){
        scan_problem("Read-only inventory","Select an evidence workspace outside the source library.");return;
    }
    const auto out=QDir(workspace).filePath("inventory-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".jsonl");
    const auto partial=out+".partial";
    {
        QFile reservation(partial);
        if(!reservation.open(QIODevice::WriteOnly|QIODevice::NewOnly)){append("Inventory evidence reservation failed");return;}
    }
    start(exe("media_cli"),{"review-inventory-jsonl",root},[this,root,out,partial](const QByteArray&){
        validate_scan_report([root,out,partial]()->QJsonObject{
        QFile input(partial);
        if(!input.open(QIODevice::ReadOnly)){throw std::runtime_error("Inventory evidence unavailable");}
        qint64 count=0,images=0,videos=0,audio=0,logicalBytes=0;
        QHash<QString,qint64> formatCounts;QJsonArray preview,offsets;
        QJsonObject categoryPages;QHash<QString,QJsonArray> categoryOffsets;
        QHash<QString,qint64> categoryCounts;
        QJsonObject footer;bool ended=false;
        while(!input.atEnd()){
            const auto position=input.pos();
            const auto line=input.readLine(256*1024+1);
            if(line.isEmpty()||!line.endsWith('\n')||line.size()>256*1024){throw std::runtime_error("Incomplete inventory record");}
            const auto row=Window::json(line);
            if(ended||row.isEmpty()||!row.value("review_only").toBool()||
                row.value("mutation_authorized").toBool(true)){throw std::runtime_error("Invalid inventory evidence");}
            const auto kind=row.value("kind").toString();
            if(kind=="footer"){
                if(!row.value("complete").toBool()||row.value("files").toInteger(-1)!=count){
                    throw std::runtime_error("Inventory coverage mismatch");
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
                throw std::runtime_error("Invalid read-only inventory file record");
            }
            const auto bytes=row.value("bytes").toInteger();
            if(bytes>std::numeric_limits<qint64>::max()-logicalBytes)throw std::runtime_error("Inventory size overflow");
            logicalBytes+=bytes;
            const auto ext=QFileInfo(relative).suffix().toUpper();formatCounts[ext.isEmpty()?QString("Other"):ext.left(24)]++;
            if(count%200==0)offsets.append(QJsonObject{{"position",position}});
            if(categoryCounts.value(media)%200==0)categoryOffsets[media].append(QJsonObject{{"position",position}});
            ++categoryCounts[media];
            if(preview.size()<200)preview.append(QJsonObject{{"path",relative},{"media",media},{"bytes",bytes}});
            ++count;
            if(media=="image")++images;else if(media=="video")++videos;else ++audio;
        }
        if(!ended){throw std::runtime_error("Inventory completion record missing");}
        input.close();
        if(!QFile::rename(partial,out)){throw std::runtime_error("Inventory evidence publication failed");}
        footer.insert("library",root);footer.insert("images",images);
        footer.insert("videos",videos);footer.insert("audio",audio);footer.insert("evidence_path",out);
        footer.insert("persistent_identity",false);footer.insert("logical_bytes",logicalBytes);footer.insert("preview",preview);
        for(const auto& media:{"image","video","audio"})categoryPages.insert(media,categoryOffsets.value(media));
        footer.insert("category_pages",categoryPages);
        QList<QPair<QString,qint64>> formats;for(auto it=formatCounts.begin();it!=formatCounts.end();++it)formats.append({it.key(),it.value()});
        std::sort(formats.begin(),formats.end(),[](const auto& x,const auto& y){return x.second>y.second||(x.second==y.second&&x.first<y.first);});
        QJsonArray leading;for(int i=0;i<qMin<qsizetype>(4,formats.size());++i)leading.append(QJsonObject{{"name",formats[i].first},{"count",formats[i].second}});
        footer.insert("formats",leading);footer.insert("row_count",count);footer.insert("offset",0);footer.insert("page_offsets",offsets);
        footer.insert("report_bytes",QFileInfo(out).size());footer.insert("report_modified",QFileInfo(out).lastModified().toMSecsSinceEpoch());
        if(count){
            const auto category=images?QString("image"):videos?QString("video"):QString("audio");
            footer.insert("category_filter",category);
            footer.insert("row_count",category=="image"?images:category=="video"?videos:audio);
            return scan_file_page(footer,2,0);
        }
        return footer;
        });
    },{},partial);
}

void Window::inspect_exact_duplicates(){
    if(process_.state()!=QProcess::NotRunning||scan_root().isEmpty()||workspace_->text().trimmed().isEmpty())return;
    const auto root=scan_root();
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
    const bool exfat=QStorageInfo(root).fileSystemType().toLower()=="exfat";
    const auto stateless=QDir(path(repo_)).filePath("intelligence/library_intelligence/exact_review.py");
    if(exfat&&(!QFileInfo(path(python_)).isFile()||!QFileInfo(stateless).isFile())){
        QFile::remove(partial);scan_problem("Exact Duplicates","Read-only exFAT review requires the packaged Python runtime.");return;
    }
    const QString program=exfat?path(python_):exe("media_cli");
    const QStringList arguments=exfat?QStringList{stateless,"--cli",exe("media_cli"),"--library",root,"--workspace",workspace}:
        QStringList{"duplicates-external",workspace,root};
    start(program,arguments,[this,root,out,partial](const QByteArray&){
        validate_scan_report([root,out,partial]()->QJsonObject{
        QFile file(partial);
        if(!file.open(QIODevice::ReadOnly)){throw std::runtime_error("Exact review evidence unavailable");}
        const auto groups_line=QString::fromUtf8(file.readLine(256)).trimmed();
        const auto members_line=QString::fromUtf8(file.readLine(256)).trimmed();
        const auto groups=QRegularExpression("^Verified groups: ([0-9]+)$").match(groups_line);
        const auto members=QRegularExpression("^Members: ([0-9]+)$").match(members_line);
        bool groups_ok=false,members_ok=false;
        const auto expected_groups=groups.captured(1).toLongLong(&groups_ok),expected_members=members.captured(1).toLongLong(&members_ok);
        if(!groups_ok||!members_ok){throw std::runtime_error("Invalid exact review counts");}
        qint64 count=0,group_count=0,group_members=0;QString prior;
        QJsonArray preview,offsets;
        while(!file.atEnd()){
            const auto position=file.pos();
            const auto line=file.readLine(256*1024+1);
            if(!line.endsWith('\n')||line.size()>256*1024||line.size()<68||line.mid(64,2)!="  "){
                throw std::runtime_error("Invalid exact duplicate record");
            }
            const auto sha=QString::fromLatin1(line.left(64));
            auto filename=QString::fromUtf8(line.mid(66));filename.chop(1);if(filename.endsWith('\r'))filename.chop(1);
            if(!analysis_review::digest(sha)||filename.isEmpty()||(!prior.isEmpty()&&sha<prior)){
                throw std::runtime_error("Invalid exact duplicate group");
            }
            if(sha!=prior){
                if(!prior.isEmpty()&&group_members<2){throw std::runtime_error("Incomplete exact duplicate group");}
                prior=sha;++group_count;group_members=0;
            }
            if(count%200==0)offsets.append(QJsonObject{{"position",position},{"group",group_count}});
            ++count;++group_members;
            if(preview.size()<200)preview.append(QJsonObject{{"sha256",sha},{"path",filename},{"group",group_count}});
        }
        if(count!=expected_members||group_count!=expected_groups||(group_count&&group_members<2)){
            throw std::runtime_error("Exact review coverage mismatch");
        }
        file.close();
        if(!QFile::rename(partial,out)){throw std::runtime_error("Unable to publish exact duplicate evidence");}
        return QJsonObject{{"library",root},{"groups",group_count},{"members",count},{"preview",preview},{"evidence_path",out},{"review_only",true},{"mutation_authorized",false},
            {"row_count",count},{"offset",0},{"page_offsets",offsets},{"report_bytes",QFileInfo(out).size()},{"report_modified",QFileInfo(out).lastModified().toMSecsSinceEpoch()}};
        });
    },{},partial);
}

bool Window::similarity_options(bool advanced,QStringList& options,QString& error)const{
    options={"--mode","sparse"};error.clear();if(!advanced)return true;
    const auto combo=[this](const char* name){const auto* widget=findChild<QComboBox*>(QLatin1String(name));return widget?widget->currentText():QString();};
    const auto checked=[this](const char* name){const auto* widget=findChild<QCheckBox*>(QLatin1String(name));return widget&&widget->isChecked();};
    const auto value=[this](const char* name){const auto* widget=findChild<QLineEdit*>(QLatin1String(name));return widget?widget->text().trimmed():QString();};
    options={"--mode",combo("settingsAdvancedSearchStrategy")=="Sparse"?QString("sparse"):QString("reference")};
    if(checked("settingsSecondaryEnabled")){
        const auto model=value("settingsSecondaryModel"),sha=value("settingsSecondaryDigest"),dims=combo("settingsSecondaryDimensions");
        if(!QFileInfo(model).isFile()||!analysis_review::digest(sha)||!QStringList{"512","576","768","960"}.contains(dims)){
            error="Secondary model configuration is incomplete. Check Settings.";return false;}
        options<<"--secondary"<<model<<"--secondary-sha256"<<sha<<"--secondary-dimensions"<<dims;
    }
    if(checked("settingsPrecisionEnabled")){
        options<<"--trusted-image-precision";
        if(combo("settingsPrecisionStrategy")=="Sparse")options<<"--image-precision-sparse";
        const auto prior=value("settingsPrecisionPrior"),sha=value("settingsPrecisionPriorDigest");
        if(!prior.isEmpty()||!sha.isEmpty()){
            if(!QFileInfo(prior).isFile()||!analysis_review::digest(sha)){error="Prior precision index configuration is incomplete. Check Settings.";return false;}
            options<<"--image-precision-prior"<<prior<<"--image-precision-prior-sha256"<<sha;
        }
    }
    return true;
}
void Window::scan_library(bool advanced){
    if(process_.state()!=QProcess::NotRunning)return;
    if(QStorageInfo(scan_root()).fileSystemType().toLower()=="exfat"){
        scan_problem("Similar Media","This volume uses exFAT, which does not provide the stable file identity required by the current similarity index. Select an NTFS library for a verified similarity scan.");return;
    }
    if(!(scan_active_?QFileInfo(path(python_)).isFile()&&QFileInfo(path(repo_)).isDir()&&QFileInfo(path(model_)).isFile()&&analysis_review::digest(sha_->text()):config())){scan_problem("Similar Media","The verified default similarity model or inference runtime is missing. Check Model inference in Settings.");return;}
    QStringList options;QString optionError;
    if(!similarity_options(advanced,options,optionError)){scan_problem("Similar Media",optionError);return;}
    const auto out=QDir(path(workspace_)).filePath("review-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".sqlite");
    if(QFileInfo::exists(out))return;
    if(scan_active_)scan_partial_file_=out;
    const auto script=QDir(path(repo_)).filePath("intelligence/library_intelligence/scale_library_review.py");
    if(!QFileInfo(script).isFile()){append("Library analysis module missing");return;}
    const auto source=scan_root();
    if(!scan_active_){groups_->clear();clear_dashboard();database_=out;review_root_=source;page_offset_=0;previous_->setEnabled(false);next_->setEnabled(false);refresh_overview_rows();}
    const QStringList args{script,"--cli",exe("media_cli"),"--review",exe("media_library_review"),
        "--image-worker",exe("media_bmp_worker"),"--video-worker",exe("media_video_worker"),
        "--workspace",path(workspace_),"--library",source,"--model",path(model_),
        "--model-sha256",sha_->text(),"--dimensions",model_dimensions_->currentText(),"--output",out};
    start(path(python_),args+options,[this,out,source](const QByteArray& b){
        auto result=json(b);
        if(result.value("complete").toBool()&&result.value("review_only").toBool()&&!result.value("mutation_authorized").toBool(true)&&QFileInfo(out).isFile()){
            if(scan_active_){result.insert("library",source);result.insert("database",out);validate_scan_report([result,out]{return scan_sql_preview(result,out,false);});}
            else load_groups();
        }else append("Library report incomplete or invalid");
    });
}

void Window::refresh_native_index(bool rebuild){
    if(semantic_running_&&rebuild){append("Index rebuild unavailable during semantic classification.");return;}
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


namespace {
QString semantic_cache(){
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
        .filePath("MediaIntelligence/Models/clip-vit-base-patch32");
}
QString read_semantic_receipt(const QString& root){
    QFile receipt(QDir(root).filePath("manifest.sha256"));
    if(!receipt.open(QIODevice::ReadOnly)||receipt.size()>128)return {};
    const auto sha=QString::fromLatin1(receipt.readAll()).trimmed();
    return analysis_review::digest(sha)?sha:QString{};
}
}
QString Window::semantic_bundle()const{
    return QDir(QCoreApplication::applicationDirPath()).filePath("models/semantic");
}
QString Window::semantic_runtime()const{
    const auto bundled=QDir(QCoreApplication::applicationDirPath()).filePath("runtime/python/python.exe");
    if(QFileInfo(bundled).isFile())return bundled;
    if(!python_->text().trimmed().isEmpty()&&QFileInfo(path(python_)).isFile())return path(python_);
    const auto detected=QStandardPaths::findExecutable("python.exe");
    return detected.contains("WindowsApps",Qt::CaseInsensitive)?QString{}:detected;
}
QString Window::semantic_script()const{
    const QString relative="intelligence/library_intelligence/semantic_classification.py";
    if(!repo_->text().trimmed().isEmpty()){
        const auto configured=QDir(path(repo_)).filePath(relative);
        if(QFileInfo(configured).isFile())return configured;
    }
    QDir directory(QCoreApplication::applicationDirPath());
    for(int level=0;level<6;++level){
        const auto file=directory.filePath(relative);
        if(QFileInfo(file).isFile())return file;
        if(!directory.cdUp())break;
    }
    return {};
}
QString Window::semantic_manifest()const{
    for(const auto& parent:{semantic_bundle(),QFileInfo(semantic_cache()).absolutePath()}){
        const auto file=QDir(parent).filePath("clip-vit-base-patch32/manifest.json");
        if(QFileInfo(file).isFile()&&!read_semantic_receipt(parent).isEmpty())return file;
    }
    return {};
}
QString Window::semantic_manifest_digest()const{
    const auto manifest=semantic_manifest();
    if(manifest.isEmpty())return {};
    QDir parent(QFileInfo(manifest).absolutePath());if(!parent.cdUp())return {};
    return read_semantic_receipt(parent.absolutePath());
}
QString Window::semantic_device()const{
    QSettings config(QSettings::IniFormat,QSettings::UserScope,"MediaIntelligence","Desktop");
    const auto value=config.value("semantic/device","Automatic").toString();
    return value=="CUDA"?"cuda":value=="CPU"?"cpu":"auto";
}
void Window::update_semantic_settings(){
    auto* status=findChild<QLabel*>("settingsSemanticStatus");
    auto* prepare=findChild<QPushButton*>("settingsSemanticPrepare");
    if(!status||!prepare)return;
    const bool installed=!semantic_manifest().isEmpty();
    const bool runtime=!semantic_runtime().isEmpty()&&!semantic_script().isEmpty();
    status->setText(!runtime?"Runtime unavailable":installed?"Installed · verify":"Not installed");
    prepare->setEnabled(runtime&&!installed);
}
void Window::verify_semantic_configuration(){
    if(process_.state()!=QProcess::NotRunning)return;
    const auto manifest=semantic_manifest(),runtime=semantic_runtime(),script=semantic_script(),sha=semantic_manifest_digest();
    if(manifest.isEmpty()||runtime.isEmpty()||script.isEmpty()){
        update_semantic_settings();QMessageBox::warning(this,"Semantic classification","Model assets or the inference runtime are missing.");return;
    }
    start(runtime,{script,"verify","--manifest",manifest,"--manifest-sha256",sha,"--device",semantic_device()},
        [this,sha](const QByteArray& raw){
            const auto result=json(raw);auto* status=findChild<QLabel*>("settingsSemanticStatus");
            const auto device=result.value("device").toString();
            if(!result.value("verified").toBool()||result.value("manifest_sha256").toString()!=sha||
                (device!="cpu"&&device!="cuda")){
                if(status)status->setText("Verification failed");return;
            }
            if(status)status->setText(device=="cuda"?"Verified · CUDA":"Verified · CPU");
        },[this](const QString& error){
            if(auto* status=findChild<QLabel*>("settingsSemanticStatus"))status->setText("Verification failed");
            QMessageBox::warning(this,"Semantic classification",error);
        });
}
void Window::prepare_semantic_model(std::function<void()> continuation){
    if(semantic_running_){append("Model installation unavailable during semantic classification.");return;}
    if(process_.state()!=QProcess::NotRunning)return;
    if(!semantic_manifest().isEmpty()){if(continuation)continuation();else verify_semantic_configuration();return;}
    const auto runtime=semantic_runtime(),script=semantic_script();
    if(runtime.isEmpty()||script.isEmpty()){
        QMessageBox::warning(this,"Semantic classification","The packaged inference runtime is missing. Install a complete application package or configure the development runtime.");return;
    }
    if(QMessageBox::question(this,"Semantic classification","Download the default CLIP model (approximately 605 MB) to local application storage? Media files are never uploaded.",
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
    const auto destination=semantic_cache();
    if(auto* status=findChild<QLabel*>("settingsSemanticStatus"))status->setText("Preparing");
    start(runtime,{script,"prepare","--model-dir",destination},[this,continuation](const QByteArray& raw){
        const auto result=json(raw);const auto sha=result.value("manifest_sha256").toString();
        update_semantic_settings();
        if(!analysis_review::digest(sha)||semantic_manifest_digest()!=sha||semantic_manifest().isEmpty()){
            QMessageBox::warning(this,"Semantic classification","Model preparation did not publish verified assets.");return;
        }
        if(continuation)continuation();else verify_semantic_configuration();
    },[this](const QString& error){update_semantic_settings();QMessageBox::warning(this,"Semantic classification",error);});
}
void Window::inspect_semantic_classification(){
    if(process_.state()!=QProcess::NotRunning)return;
    QDialog dialog(this);dialog.setWindowTitle("Semantic Classification");dialog.setMinimumWidth(400);
    auto* layout=new QVBoxLayout(&dialog);
    auto* group=new QFrame;group->setObjectName("settingsGroup");auto* rows=new QVBoxLayout(group);
    rows->setContentsMargins(12,8,12,8);rows->setSpacing(8);
    auto* classify=new QPushButton("Classify library");auto* open=new QPushButton("Open classification");
    mark_primary(classify);rows->addWidget(classify);rows->addWidget(open);layout->addWidget(group);
    int operation=0;
    connect(classify,&QPushButton::clicked,&dialog,[&]{operation=1;dialog.accept();});
    connect(open,&QPushButton::clicked,&dialog,[&]{operation=2;dialog.accept();});
    if(dialog.exec()!=QDialog::Accepted)return;
    if(operation==2){
        const auto database=QFileDialog::getOpenFileName(this,"Open classification",path(workspace_),"SQLite (*.sqlite)");
        if(!database.isEmpty())show_semantic_classification(database);return;
    }
    if(operation!=1)return;
    ensure_scan_environment([this]{prepare_semantic_model([this]{run_semantic_classification();});});
}
bool Window::block_semantic_mutation(){
    if(!semantic_running_)return false;
    append("File-changing operations are unavailable during semantic classification.");
    return true;
}
void Window::update_semantic_activity(){
    if(!semantic_activity_)return;
    QString detail;
    if(semantic_running_){
        detail=semantic_cancel_requested_?QString("Cancelling"):semantic_stage_.isEmpty()?QString("Starting"):semantic_stage_;
        if(semantic_total_>=0){
            detail+=QString(" · %1 / %2").arg(QLocale().toString(semantic_done_),QLocale().toString(semantic_total_));
        }
        if(semantic_total_<0&&semantic_done_>0)detail+=QString(" · %1 found").arg(QLocale().toString(semantic_done_));
        if(!semantic_actual_device_.isEmpty())detail+=" · "+semantic_actual_device_.toUpper();
        if(semantic_clock_.isValid())detail+=QString(" · %1 s").arg(semantic_clock_.elapsed()/1000);
    }
    semantic_activity_->setVisible(semantic_running_);
    semantic_activity_->setText(semantic_running_?"Classification\n"+detail:QString());
    if(auto* button=findChild<QToolButton*>("commandScan"))button->setToolTip(semantic_running_?"Semantic Classification: "+detail:QString("Batch media discovery and inventory"));
    if(scan_kind_==3&&!scan_active_&&scan_progress_){
        scan_progress_->setVisible(semantic_running_);
        if(semantic_running_){
            scan_status_->setText(detail);
            if(semantic_total_>0){scan_progress_->setRange(0,static_cast<int>(semantic_total_));scan_progress_->setValue(static_cast<int>(semantic_done_));}
            else scan_progress_->setRange(0,0);
        }
    }
}
void Window::read_semantic_progress(const QByteArray& bytes){
    // Only the dedicated child's structured stderr protocol may update progress.
    // Keep diagnostics bounded even if a native subprocess produces large output.
    semantic_line_+=bytes;
    if(semantic_line_.size()>128*1024)semantic_line_=semantic_line_.right(128*1024);
    static const QByteArray prefix("MI_SEMANTIC_PROGRESS ");
    for(;;){
        const auto end=semantic_line_.indexOf('\n');
        if(end<0)break;
        auto line=semantic_line_.left(end).trimmed();semantic_line_.remove(0,end+1);
        if(!line.startsWith(prefix)){
            semantic_stderr_=(semantic_stderr_+line+'\n').right(8192);
            continue;
        }
        const auto progress=json(line.mid(prefix.size()));
        const auto stage=progress.value("stage").toString();
        const auto done=progress.value("done").toInteger(-1),total=progress.value("total").toInteger(-1);
        const auto device=progress.value("device").toString();
        if(!QStringList{"Verifying model","Loading model","Initializing inference","Checking inference","Discovering media","Decoding","Inference","Classifying","Verifying results"}.contains(stage)||
            done<0||done>2000000||total>2000000||(total>=0&&done>total)||
            (semantic_total_>=0&&(total!=semantic_total_||done<semantic_done_))||
            (!device.isEmpty()&&device!="cpu"&&device!="cuda"))continue;
        semantic_stage_=stage;semantic_done_=done;semantic_total_=total;
        if(!device.isEmpty())semantic_actual_device_=device;
    }
    update_semantic_activity();
}
void Window::complete_semantic_close(){
    if(semantic_close_pending_&&!semantic_running_&&!scan_active_&&!scan_worker_&&
        process_.state()==QProcess::NotRunning){
        QTimer::singleShot(0,this,[this]{if(semantic_close_pending_)QCoreApplication::quit();});
    }
}
void Window::release_semantic_job(){
#ifdef Q_OS_WIN
    if(semantic_job_){CloseHandle(static_cast<HANDLE>(semantic_job_));semantic_job_=nullptr;}
#endif
}
void Window::cancel_semantic_job(){
    if(!semantic_running_||semantic_cancel_requested_)return;
    semantic_cancel_requested_=true;update_semantic_activity();refresh_scan_controls();
    if(semantic_process_){
        // Close the private control pipe. The Python worker first attempts a
        // cooperative exit, including its normal SQLite cleanup.
        semantic_process_->closeWriteChannel();
        const QPointer<QProcess> child=semantic_process_;
        QTimer::singleShot(1500,this,[this,child]{
            if(!child||semantic_process_!=child.data()||!semantic_cancel_requested_)return;
#ifdef Q_OS_WIN
            // No breakaway is enabled: the job contains the classifier and
            // every native decoder descendant, not unrelated Python processes.
            if(semantic_job_)TerminateJobObject(static_cast<HANDLE>(semantic_job_),125);
#endif
            child->kill();
        });
    }
}
void Window::finish_semantic_job(const QString& status,const QJsonObject& result){
    semantic_running_=false;semantic_timer_.stop();release_semantic_job();
    const bool cancelled=semantic_cancel_requested_;semantic_cancel_requested_=false;
    const auto finalStatus=cancelled?QString("Cancelled"):status;
    semantic_timeout_=false;semantic_retried_cpu_=false;
    // Only the job-specific unpublished SQLite staging file may be removed.
    if(cancelled&&!semantic_staging_.isEmpty()){
        for(const auto& name:{semantic_staging_,semantic_staging_+"-journal",semantic_staging_+"-wal",semantic_staging_+"-shm"}){
            const QFileInfo file(name);if(file.isFile()&&!file.isSymLink()&&!QFile::remove(name))append("Unpublished classification staging retained: "+name);
        }
    }
    semantic_staging_.clear();semantic_status_=finalStatus;semantic_stage_.clear();
    if(!cancelled&&!result.isEmpty())scan_reports_[3]=result;
    if(scan_kind_==3){
        const auto report=scan_reports_[3];scan_database_=report.value("database").toString();scan_result_source_=report.value("library").toString();
        render_scan_report();scan_status_->setText(finalStatus);
    }
    update_semantic_activity();update_scan_path();update_overview_detail();complete_semantic_close();
}
void Window::start_semantic_job(const QString& program,const QStringList& arguments,const QString& source,const QString& database,const QString& sha){
    if(semantic_running_||semantic_close_pending_)return;
    semantic_cancel_requested_=false;semantic_timeout_=false;
    semantic_running_=true;semantic_source_=source;semantic_stage_="Starting";semantic_status_="Starting";
    semantic_done_=0;semantic_total_=-1;semantic_actual_device_.clear();semantic_output_.clear();semantic_stderr_.clear();semantic_line_.clear();semantic_output_overflow_=false;
    semantic_clock_.start();semantic_timer_.start(1000);
    // Transfer ownership from the short workspace preflight to an independent
    // read-only process. Foreground analysis actions keep their own QProcess.
    if(scan_active_)finish_scan("Starting");
    auto* child=new QProcess(this);semantic_process_=child;
    auto environment=QProcessEnvironment::systemEnvironment();
    const QDir runtime(QFileInfo(program).absolutePath());
    const auto prefix=runtime.absolutePath()+QDir::listSeparator()+runtime.filePath("Scripts")+QDir::listSeparator()+runtime.filePath("Library/bin");
    environment.insert("PATH",prefix+QDir::listSeparator()+environment.value("PATH"));
    environment.insert("PYTHONNOUSERSITE","1");environment.remove("PYTHONPATH");environment.remove("PYTHONHOME");
    child->setProcessEnvironment(environment);
    child->setProgram(program);
    // A production Python process must wait for the desktop's authorization
    // byte before reading media or spawning any children.
    const bool python=QFileInfo(program).fileName().startsWith("python",Qt::CaseInsensitive);
    if(python){
        const auto staging=database+".partial";
        if(QFileInfo::exists(staging)||QFileInfo(staging).isSymLink()){
            semantic_process_=nullptr;child->deleteLater();finish_semantic_job("Classification staging already exists");return;
        }
        semantic_staging_=staging;
    }
    child->setArguments(python?QStringList{"-B","-u"}+arguments+QStringList{"--desktop-controlled"}:arguments);
    connect(child,&QProcess::started,this,[this,child,python]{
        if(semantic_process_!=child)return;
        if(semantic_cancel_requested_){child->kill();return;}
#ifdef Q_OS_WIN
        const HANDLE job=CreateJobObjectW(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        const HANDLE process=OpenProcess(PROCESS_SET_QUOTA|PROCESS_TERMINATE,FALSE,static_cast<DWORD>(child->processId()));
        const bool assigned=job&&process&&SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,static_cast<DWORD>(sizeof(limits)))&&AssignProcessToJobObject(job,process);
        if(process)CloseHandle(process);
        if(!assigned){
            if(job)CloseHandle(job);
            semantic_stderr_="Unable to contain the classification process tree";
            child->kill();return;
        }
        semantic_job_=job;
#endif
        if(python&&child->write("G",1)!=1){semantic_stderr_="Unable to authorize the classification process";child->kill();}
    });
    connect(child,&QProcess::readyReadStandardOutput,this,[this,child]{
        const auto bytes=child->readAllStandardOutput();
        if(semantic_output_.size()+bytes.size()>16*1024*1024){semantic_output_overflow_=true;child->kill();return;}
        semantic_output_+=bytes;
    });
    connect(child,&QProcess::readyReadStandardError,this,[this,child]{read_semantic_progress(child->readAllStandardError());});
    connect(child,&QProcess::errorOccurred,this,[this,child](QProcess::ProcessError error){
        if(error!=QProcess::FailedToStart)return;
        semantic_process_=nullptr;child->deleteLater();finish_semantic_job("Classification could not start: "+child->errorString());
    });
    connect(child,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this,child,program,arguments,source,database,sha](int code,QProcess::ExitStatus status){
        if(semantic_process_!=child)return;
        const auto tail=child->readAllStandardOutput();
        if(semantic_output_.size()+tail.size()>16*1024*1024)semantic_output_overflow_=true;else semantic_output_+=tail;
        read_semantic_progress(child->readAllStandardError());
        semantic_process_=nullptr;child->deleteLater();release_semantic_job();
        if(semantic_cancel_requested_){finish_semantic_job("Cancelled");return;}
        if(semantic_timeout_&&!semantic_retried_cpu_&&semantic_actual_device_=="cuda"&&semantic_device()=="auto"){
            semantic_running_=false;semantic_timer_.stop();semantic_retried_cpu_=true;
            auto retry=arguments;const auto index=retry.indexOf("--device");
            if(index>=0&&index+1<retry.size()){
                retry[index+1]="cpu";semantic_staging_.clear();
                scan_status_->setText("GPU initialization timed out; retrying on CPU");
                start_semantic_job(program,retry,source,database,sha);return;
            }
        }
        if(code!=0||status!=QProcess::NormalExit||semantic_output_overflow_){
            const auto diagnostic=QString::fromUtf8(semantic_stderr_+semantic_line_).trimmed();
            append("Semantic classification failed: "+diagnostic);
            finish_semantic_job(diagnostic.isEmpty()?QString("Classification failed (exit %1)").arg(code):diagnostic.right(300));return;
        }
        auto result=json(semantic_output_);
        if(!result.value("complete").toBool()||!result.value("review_only").toBool()||
            result.value("mutation_authorized").toBool(true)||result.value("qualified_accuracy").toBool(true)||
            result.value("model_manifest_sha256").toString()!=sha||
            QFileInfo(database).canonicalFilePath().isEmpty()||
            QFileInfo(result.value("database").toString()).canonicalFilePath()!=QFileInfo(database).canonicalFilePath()){
            finish_semantic_job("Invalid classification evidence");return;
        }
        result.insert("library",source);semantic_stage_="Verifying results";update_semantic_activity();
        auto evidence=std::make_shared<QJsonObject>();auto error=std::make_shared<QString>();
        auto* validator=QThread::create([result,database,evidence,error]{
            try{
                *evidence=scan_sql_preview(result,database,true);
                const auto counts=result.value("counts").toObject();QString top;qint64 largest=0;
                for(const auto& name:{"People","Nature","City","Animals","Food","Travel","Sports","Documents","Screenshots","Objects"}){
                    const auto count=counts.value(name).toInteger();
                    if(count>largest){largest=count;top=name;}
                }
                if(!top.isEmpty())*evidence=scan_sql_preview(result,database,true,0,top);
            }
            catch(const std::exception& exc){*error=QString::fromUtf8(exc.what());}
            catch(...){*error="Classification evidence verification failed";}
        });
        semantic_validation_=validator;
        connect(validator,&QThread::finished,this,[this,validator,evidence,error]{
            semantic_validation_=nullptr;validator->deleteLater();
            if(semantic_cancel_requested_){finish_semantic_job("Cancelled");return;}
            if(!error->isEmpty()||evidence->isEmpty()){append(*error);finish_semantic_job("Classification evidence verification failed");return;}
            finish_semantic_job("Completed",*evidence);
        });
        validator->start();
    });
    update_semantic_activity();update_scan_path();update_overview_detail();
    child->start();
}
void Window::run_semantic_classification(){
    if(semantic_close_pending_){finish_scan("Cancelled");return;}
    if(semantic_running_)return;
    const auto root=scan_root();
    const auto workspace=QFileInfo(path(workspace_)).canonicalFilePath();
    const auto manifest=semantic_manifest(),sha=semantic_manifest_digest(),runtime=semantic_runtime(),script=semantic_script();
    if(process_.state()!=QProcess::NotRunning||root.isEmpty()||workspace.isEmpty()||!QFileInfo(root).isDir()||
        !QFileInfo(workspace).isDir()||LibraryView::within_root(root,workspace)||LibraryView::within_root(workspace,root)||root.compare(workspace,Qt::CaseInsensitive)==0||
        manifest.isEmpty()||runtime.isEmpty()||script.isEmpty()||!analysis_review::digest(sha)){
        scan_problem("Semantic classification","Local classification model or runtime unavailable. Prepare the model in Settings before scanning.");return;
    }
    const auto out=QDir(workspace).filePath("semantic-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".sqlite");
    start_semantic_job(runtime,{script,"scan","--library",root,"--workspace",workspace,"--manifest",manifest,
        "--manifest-sha256",sha,"--device",semantic_device(),"--cli",exe("media_cli"),"--image-worker",exe("media_bmp_worker"),
        "--video-worker",exe("media_video_worker"),"--output",out},root,out,sha);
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
