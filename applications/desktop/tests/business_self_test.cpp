#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"
#include "../components/evidence_canvas.hpp"
#include <QEventLoop>
#include <QFileSystemModel>
#include <QListView>
#include "../components/library_thumbnails.hpp"
#include <cstdio>

bool Window::business_self_test(){
    const auto fail=[](const QString& reason){
        std::fprintf(stderr,"Desktop business self-test failed: %s\n",qPrintable(reason));
        std::fflush(stderr);return false;
    };
    const auto parent=qEnvironmentVariable("MEDIA_CI_WORKSPACE_PARENT",QDir::tempPath());
    QTemporaryDir fixture(QDir(parent).filePath("qt-business-XXXXXX"));
    if(!fixture.isValid())return fail("fixture");
    const auto source_dir=fixture.filePath("library"),workspace=fixture.filePath("workspace");
    if(!QDir().mkpath(source_dir))return fail("library creation");
    const auto image=QDir(source_dir).filePath("first.png"),copy=QDir(source_dir).filePath("second.png");
    QImage raster(32,24,QImage::Format_RGB888);raster.fill(QColor(23,91,164));
    if(!raster.save(image,"PNG")||!QFile::copy(image,copy))return fail("PNG fixture");
    const auto sha=evidence_hash(image);
    if(!analysis_review::digest(sha))return fail("fixture digest");
    bin_->setText(QCoreApplication::applicationDirPath());
    workspace_->setText(workspace);library_->setText(source_dir);
    QProcess init;
    init.start(exe("media_cli"),{"workspace-init",workspace});
    if(!init.waitForStarted(3000)||!init.waitForFinished(10000)||init.exitStatus()!=QProcess::NormalExit||init.exitCode()!=0){
        if(init.state()!=QProcess::NotRunning){init.kill();init.waitForFinished(2000);}
        return fail("private workspace initialization: "+QString::fromUtf8(init.readAllStandardError()));
    }
    // Exercise the actual Scan page and path toggle. A browser root containing
    // the private workspace is deliberately different from the selected child.
    library_->setText(fixture.path());
    library_view_->select_file(image);
    auto expectedRoot=QFileInfo(source_dir).canonicalFilePath();
    if(library_view_->current_directory()!=expectedRoot)return fail("Library child path selection");
    auto* libraryCommand=findChild<QToolButton*>("commandLibrary");
    auto* scanCommand=findChild<QToolButton*>("commandScan");
    auto* sidebar=findChild<QListWidget*>("folderNavigation");
    if(!libraryCommand||!scanCommand||!sidebar)return fail("Scan navigation");
    libraryCommand->click();
    auto* pathWidget=sidebar->itemWidget(sidebar->item(sidebar->count()-1));
    auto* toggle=pathWidget?pathWidget->findChild<QPushButton*>("libraryUseCurrentPath"):nullptr;
    if(!toggle||!toggle->isEnabled())return fail("Library path switch unavailable");
    if(!toggle->isChecked())toggle->click();
    scanCommand->click();
    if(pages_->currentIndex()!=scan_page_index_||!scan_start_->isEnabled()||
        scan_path_->toolTip()!=expectedRoot)return fail("Scan selected source");
    const auto scan_operation=[&](int kind){
        sidebar->setCurrentRow(kind);
        if(scan_kind_!=kind||!scan_start_->isEnabled())return false;
        bool completed=false;QString dialogError;
        QEventLoop loop;QTimer poll,deadline;poll.setInterval(25);deadline.setSingleShot(true);
        connect(&poll,&QTimer::timeout,&loop,[&]{
            // A warning must fail the test, not block its event loop.
            for(auto* widget:QApplication::topLevelWidgets()){
                auto* message=qobject_cast<QMessageBox*>(widget);
                if(message&&message->isVisible()){dialogError=message->text();message->reject();return;}
            }
            if(!scan_active_&&!scan_worker_&&process_.state()==QProcess::NotRunning){
                completed=scan_status_->text()=="Completed"&&scan_evidence_->topLevelItemCount()>0;
                loop.quit();
            }
        });
        connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
        poll.start();deadline.start(20000);
        scan_start_->click();loop.exec();poll.stop();
        if(process_.state()!=QProcess::NotRunning){process_.kill();process_.waitForFinished(2000);}
        if(scan_worker_){scan_worker_->wait();QCoreApplication::processEvents();}
        if(!completed||!dialogError.isEmpty()){
            std::fprintf(stderr,"Scan kind %d: status=%s dialog=%s\\n",kind,
                qPrintable(scan_status_->text()),qPrintable(dialogError));
        }
        return completed&&dialogError.isEmpty()&&panel_->isEnabled()&&
            pages_->currentIndex()==scan_page_index_&&scan_result_source_==expectedRoot&&
            !scan_active_&&!scan_worker_;
    };
    // Other analysis features still intentionally present evidence in dialogs.
    // Preserve those end-to-end checks separately.
    const auto operation=[this](const QString& title,const std::function<void()>& invoke){
        bool displayed=false;
        QEventLoop loop;QTimer poll,deadline;poll.setInterval(25);deadline.setSingleShot(true);
        connect(&poll,&QTimer::timeout,&loop,[&]{
            for(auto* widget:QApplication::topLevelWidgets()){
                auto* dialog=qobject_cast<QDialog*>(widget);
                if(dialog&&dialog->isVisible()&&dialog->windowTitle()==title){
                    displayed=true;dialog->accept();loop.quit();return;
                }
            }
        });
        connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
        poll.start();deadline.start(20000);
        invoke();loop.exec();poll.stop();
        if(process_.state()!=QProcess::NotRunning){
            process_.kill();process_.waitForFinished(2000);
        }
        return displayed&&process_.state()==QProcess::NotRunning;
    };
    if(!scan_operation(2))return fail("read-only inventory Scan page dispatch");
    const auto inventorySummary=scan_reports_[2];
    if(inventorySummary.value("files").toInteger()!=2||inventorySummary.value("images").toInteger()!=2||
        inventorySummary.value("logical_bytes").toInteger()!=2*QFileInfo(image).size()||
        scan_evidence_->headerItem()->text(0)!="File"||scan_evidence_->topLevelItemCount()!=2)
        return fail("inventory statistics and displayed records");
    const auto inventories=QDir(workspace).entryList({"inventory-*.jsonl"},QDir::Files);
    if(inventories.size()!=1)return fail("inventory publication");
    {
        QFile report(QDir(workspace).filePath(inventories[0]));
        if(!report.open(QIODevice::ReadOnly))return fail("inventory report");
        int count=0;bool complete=false;
        while(!report.atEnd()){
            const auto row=json(report.readLine());
            if(row.value("kind").toString()=="footer")complete=row.value("complete").toBool()&&row.value("files").toInt()==2;
            else if(row.value("sha256").toString()==sha)++count;
        }
        if(!complete||count!=2)return fail("inventory source digest or coverage");
    }
    if(!scan_operation(0))return fail("exact duplicate Scan page dispatch");
    if(scan_reports_[0].value("groups").toInteger()!=1||scan_reports_[0].value("members").toInteger()!=2||
        scan_evidence_->headerItem()->text(0)!="Group"||scan_evidence_->topLevelItemCount()!=2)
        return fail("exact duplicate result layout and coverage");
    sidebar->setCurrentRow(2);
    if(scan_evidence_->topLevelItemCount()!=2||scan_reports_[2]!=inventorySummary||scan_status_->text()!="Completed")
        return fail("independent Scan results retained on switching pages");
    const auto duplicates=QDir(workspace).entryList({"exact-duplicates-*.txt"},QDir::Files);
    if(duplicates.size()!=1)return fail("exact duplicate publication");
    {
        QFile report(QDir(workspace).filePath(duplicates[0]));
        if(!report.open(QIODevice::ReadOnly)||report.readLine().trimmed()!="Verified groups: 1"||
            report.readLine().trimmed()!="Members: 2")return fail("exact duplicate counts");
    }
    // Cross a real on-disk page boundary, including a duplicate group
    // that spans pages. The original two-file evidence remains intact.
    const auto pagingDir=fixture.filePath("paging");
    if(!QDir().mkpath(pagingDir))return fail("Scan paging fixture");
    for(int i=0;i<205;++i){
        const auto destination=QDir(pagingDir).filePath(QString("media-%1.png").arg(i,3,10,QChar('0')));
        if(!QFile::copy(image,destination))return fail("Scan paging media fixture");
    }
    library_view_->select_file(QDir(pagingDir).filePath("media-000.png"));
    expectedRoot=QFileInfo(pagingDir).canonicalFilePath();
    if(library_view_->current_directory()!=expectedRoot)return fail("Scan paging source");
    const auto pageCheck=[&](int kind){
        if(!scan_operation(kind)||scan_reports_[kind].value("row_count").toInteger()!=205||
            scan_evidence_->topLevelItemCount()!=200||!scan_next_->isEnabled()||scan_previous_->isEnabled())return false;
        const auto move=[&](int direction){
            QEventLoop loop;QTimer poll,deadline;poll.setInterval(15);deadline.setSingleShot(true);
            connect(&poll,&QTimer::timeout,&loop,[&]{if(!scan_worker_)loop.quit();});
            connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);poll.start();deadline.start(10000);
            (direction>0?scan_next_:scan_previous_)->click();loop.exec();
            if(scan_worker_){scan_worker_->wait();QCoreApplication::processEvents();return false;}
            return true;
        };
        if(!move(1)||scan_reports_[kind].value("offset").toInteger()!=200||scan_evidence_->topLevelItemCount()!=5||
            !scan_previous_->isEnabled()||scan_next_->isEnabled())return false;
        if(kind==0&&scan_evidence_->topLevelItem(0)->text(0)!="1")return false;
        return move(-1)&&scan_reports_[kind].value("offset").toInteger()==0&&scan_evidence_->topLevelItemCount()==200;
    };
    if(!pageCheck(2)||!pageCheck(0))return fail("asynchronous Scan pagination and group continuity");
    library_->setText(source_dir);
    if(!operation("Installed image capabilities",[this]{inspect_format_capabilities();}))
        return fail("installed image capability query");
    if(!operation("Native RGB8 raster",[this,image]{export_native_evidence(0,"image-rgb-appcontainer",image);}))
        return fail("native image export dispatch");
    const auto exports=QDir(workspace).entryList({"native-*.rgb8"},QDir::Files);
    if(exports.size()!=1)return fail("native raster publication");
    {
        QFile report(QDir(workspace).filePath(exports[0]));
        if(!report.open(QIODevice::ReadOnly))return fail("native raster open");
        const auto header=json(report.readLine());
        const auto pixels=report.readAll();
        if(header.value("source_sha256").toString()!=sha||header.value("width").toInt()!=32||
            header.value("height").toInt()!=24||pixels.size()!=32*24*3)
            return fail("native raster extent");
        for(qsizetype i=0;i<pixels.size();i+=3){
            if(static_cast<unsigned char>(pixels[i])!=23||static_cast<unsigned char>(pixels[i+1])!=91||
                static_cast<unsigned char>(pixels[i+2])!=164)return fail("native raster pixel oracle");
        }
    }
    // Keep the standalone Image workspace distinct from Library Details.
    select_service(ImageService);
    auto& imageView=services_[ImageService];
    if(imageView.operation->count()!=1||imageView.operation->itemText(0)!="Evidence heatmaps"||!imageView.operation->isHidden())
        return fail("Duplicate Library Details operations in Image");
    imageView.root.clear();imageView.operation->setCurrentIndex(0);
    imageView.source->setText(fixture.filePath("missing.png"));imageView.run->click();
    if(service_active_||process_.state()!=QProcess::NotRunning||
        imageView.status->text()!="Choose a supported local image")
        return fail("Image heatmap invalid source dispatch");
    // Quality, precision and color are still backed by the same native
    // observation used by the automatic Library Details analysis.
    QProcess nativeAnalysis;
    nativeAnalysis.start(QCoreApplication::applicationFilePath(),{"--library-analysis",image,"image",path(bin_)});
    if(!nativeAnalysis.waitForStarted(3000)||!nativeAnalysis.waitForFinished(30000)){
        nativeAnalysis.kill();nativeAnalysis.waitForFinished(2000);return fail("Library image analysis timeout");
    }
    const auto native=json(nativeAnalysis.readAllStandardOutput());
    if(nativeAnalysis.exitStatus()!=QProcess::NormalExit||nativeAnalysis.exitCode()!=0||
        !analysis_review::accepted(native,sha)||native.value("width").toInt()!=32||native.value("height").toInt()!=24)
        return fail("Library image evidence: "+QString::fromUtf8(nativeAnalysis.readAllStandardError()));
    // A portrait heatmap must fit both axes at small and large window sizes.
    EvidenceCanvas canvas;QImage portrait(240,1000,QImage::Format_RGB32);portrait.fill(Qt::red);canvas.set_image(portrait);
    for(const auto size:{QSize(600,260),QSize(310,140),QSize(840,500)}){
        canvas.resize(size);
        const auto fit=canvas.fitted_rect();
        if(fit.isEmpty()||!canvas.rect().contains(fit)||qAbs(double(fit.width())/fit.height()-.24)>.01)
            return fail("Heatmap fit geometry");
        const auto rendered=canvas.grab().toImage();
        if(rendered.isNull()||rendered.pixelColor(fit.center())!=QColor(Qt::red))
            return fail("Heatmap actual paint");
    }
    if(evidence_hash(image)!=sha||evidence_hash(copy)!=sha||!QDir(workspace).entryList({"*.partial"},QDir::Files).isEmpty())
        return fail("source preservation or unpublished evidence");
    std::fprintf(stdout,"Desktop business integration: PASS (inventory, exact duplicates, capabilities, native raster)\n");
    std::fflush(stdout);return true;
}

bool Window::thumbnail_self_test(){
    const auto fail=[](const QString& reason){
        std::fprintf(stderr,"Thumbnail viewport qualification failed: %s\n",qPrintable(reason));return false;
    };
    QTemporaryDir fixture(QDir(qEnvironmentVariable("MEDIA_CI_WORKSPACE_PARENT",QDir::tempPath())).filePath("qt-thumbnails-XXXXXX"));
    if(!fixture.isValid())return fail("fixture directory");
    const auto library=fixture.filePath("library"),cache=fixture.filePath("cache"),preview=fixture.filePath("preview");
    if(!QDir().mkpath(library)||!QDir().mkpath(cache)||!QDir().mkpath(preview))return fail("fixture layout");
    struct Environment {
        QByteArray cache=qgetenv("MEDIA_DESKTOP_THUMBNAIL_CACHE"),preview=qgetenv("MEDIA_DESKTOP_PREVIEW_PARENT");
        ~Environment(){
            if(cache.isNull())qunsetenv("MEDIA_DESKTOP_THUMBNAIL_CACHE");else qputenv("MEDIA_DESKTOP_THUMBNAIL_CACHE",cache);
            if(preview.isNull())qunsetenv("MEDIA_DESKTOP_PREVIEW_PARENT");else qputenv("MEDIA_DESKTOP_PREVIEW_PARENT",preview);
        }
    } environment;
    qputenv("MEDIA_DESKTOP_THUMBNAIL_CACHE",cache.toUtf8());
    qputenv("MEDIA_DESKTOP_PREVIEW_PARENT",preview.toUtf8());
    QStringList sources,digests;
    for(int i=0;i<32;++i){
        const auto path=QDir(library).filePath(QString("fixture-%1.bmp").arg(i,3,10,QChar('0')));
        QImage image(320,240,QImage::Format_RGB888);image.fill(QColor(24+i,80,160));
        if(!image.save(path,"BMP"))return fail("write source fixture");
        sources<<path;digests<<evidence_hash(path);
    }
    struct Result {qint64 first{-1},complete{-1},max_gap{};int loaded{};};
    const auto pass=[&]{
        Result result;
        QFileSystemModel model;
        model.setFilter(QDir::Files|QDir::AllDirs|QDir::NoDotAndDotDot);
        model.setNameFilters({"*.bmp"});model.setNameFilterDisables(false);
        QListView view;
        view.setModel(&model);view.setViewMode(QListView::IconMode);
        view.setFlow(QListView::LeftToRight);view.setWrapping(true);
        view.setResizeMode(QListView::Adjust);view.setMovement(QListView::Static);
        view.setGridSize(QSize(108,100));view.setIconSize(QSize(64,64));
        view.resize(1200,550);
        auto* thumbnails=new LibraryThumbnails(&view,&model);view.setItemDelegate(thumbnails);
        thumbnails->configure([](const QString& source){
            return QStringList{QCoreApplication::applicationFilePath(),"--library-thumbnail",source,"image",QCoreApplication::applicationDirPath()};
        },[&](const QString& source){return LibraryView::within_root(library,source);});
        view.setRootIndex(model.setRootPath(library));view.show();
        thumbnails->set_active(true);
        QEventLoop loop;QTimer timer;timer.setInterval(15);
        QElapsedTimer elapsed;elapsed.start();qint64 last=0;
        connect(&timer,&QTimer::timeout,&loop,[&]{
            const auto now=elapsed.elapsed();result.max_gap=qMax(result.max_gap,now-last);last=now;
            int count=0;
            for(qsizetype i=0;i<sources.size();++i){
                const auto picture=thumbnails->thumbnail(sources[i]);
                if(picture.isNull())continue;
                const auto pixel=picture.toImage().pixelColor(picture.width()/2,picture.height()/2);
                if(qAbs(pixel.red()-(24+static_cast<int>(i)))<=5&&qAbs(pixel.green()-80)<=5&&qAbs(pixel.blue()-160)<=5)++count;
            }
            result.loaded=count;
            if(count&&result.first<0)result.first=now;
            if(count==sources.size()){result.complete=now;loop.quit();}
            else if(now>=40000)loop.quit();
        });
        timer.start();loop.exec();timer.stop();
        thumbnails->set_active(false);
        return result;
    };
    const auto cold=pass(),warm=pass();
    for(qsizetype i=0;i<sources.size();++i)if(evidence_hash(sources[i])!=digests[i])return fail("source changed");
    const QJsonObject result{{"cold_first_ms",cold.first},{"cold_complete_ms",cold.complete},
        {"warm_first_ms",warm.first},{"warm_complete_ms",warm.complete},
        {"cold_max_event_gap_ms",cold.max_gap},{"warm_max_event_gap_ms",warm.max_gap},
        {"cold_loaded",cold.loaded},{"warm_loaded",warm.loaded},{"source_preserved",true}};
    const auto report=QJsonDocument(result).toJson(QJsonDocument::Compact);
    std::fprintf(stdout,"%s\n",report.constData());std::fflush(stdout);
    if(cold.loaded!=32||warm.loaded!=32||cold.complete<0||warm.complete<0||
        cold.max_gap>1000||warm.max_gap>1000)return fail("viewport coverage or GUI responsiveness");
    return true;
}
