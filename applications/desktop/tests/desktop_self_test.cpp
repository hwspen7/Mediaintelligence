#include "../../../interfaces/storage_engine/media_formats.hpp"
#include <QTextDocument>
#include <QRegularExpression>
#include <QJsonArray>
#include <QFileSystemModel>
#include "../shell/main_window.hpp"
#include "../shell/library_disk_paging.hpp"
#include "../shell/window_frame.hpp"
#include "../components/ribbon_button.hpp"
#include "../components/library_thumbnails.hpp"
#include "../components/library_report_format.hpp"
#include "../services/quick_scan.hpp"
#include "../video_contact.hpp"
#include "../analysis_review.hpp"
#include <QEnterEvent>
#include <QEventLoop>
#include <QKeyEvent>
#include <QImage>
#include <QSet>
#include <QScrollBar>
#include <QRawFont>
#include <QFontDatabase>

#include <cstdio>

bool Window::self_test(){
    const auto fail=[](int line,const char* check,const QString& detail=QString()){
        std::fprintf(stderr,"Desktop self-test failed at %s:%d (%s)\n",__FILE__,line,check);
        if(!detail.isEmpty())std::fprintf(stderr,"%s\n",qPrintable(detail));
        std::fflush(stderr);
        qCritical("Desktop self-test failed at line %d (%s)",line,check);
        const auto report=qEnvironmentVariable("MEDIA_DESKTOP_TEST_REPORT");
        if(!report.isEmpty()){
            QFile file(report);
            if(file.open(QIODevice::WriteOnly|QIODevice::Truncate)){
                file.write(QString("FAIL %1:%2 (%3)\n").arg(QString::fromUtf8(__FILE__)).arg(line).arg(QString::fromUtf8(check)).toUtf8());
                if(!detail.isEmpty())file.write((detail+'\n').toUtf8());
            }
        }
        return false;
    };
        {
        const QJsonObject audio{{"review_only",true},{"complete",true},{"mutation_authorized",false},
            {"source_sha256",QString(64,'a')},{"audio_sample_domain","bounded_float64"},
            {"audio",QJsonObject{{"channels",2},{"decoded_seconds",47.41515},{"informative_fraction",1.0},
                {"pcm_clipped_fraction",0.0},{"pcm_peak",.7951939},{"pcm_rms",.133653},{"rate",44100}}},
            {"channel_quality",QJsonObject{{"cancellation_ratio",.9868346},{"channels",QJsonArray{
                QJsonObject{{"index",0},{"dc",6.490465e-6},{"block_rms_max",.271175},{"crest_factor",5.70327}},
                QJsonObject{{"index",1},{"dc",0.0}}}}}}};
        const auto shown=library_report_format::display(audio,"audio");
        for(const auto& expected:QStringList{"Audio properties:","Duration: 47.42 s","Sample rate: 44.1 kHz",
            "Channels: 2","Signal level:","Peak amplitude: 0.795194","Clipped samples: 0%",
            "Channel 1:","Channel 2:","RMS amplitude: 0.133653"})
            if(!shown.contains(expected))return fail(__LINE__,"audio report readability",shown);
        for(const auto& unwanted:QStringList{"bounded_float64","Sample representation","Informative audio","Block RMS","Source SHA-256","Review only","Mutation authorized","Index:","Yes","No:"})
            if(shown.contains(unwanted))return fail(__LINE__,"internal audio fields in presentation",shown);
        bool dc_ok=false;
        const auto dc=library_report_format::scalar("dc",QJsonValue(6.490465e-6)).toDouble(&dc_ok);
        if(!dc_ok||qAbs(dc-6.490465e-6)>1e-10||dc==0)
            return fail(__LINE__,"small nonzero audio value preserved",shown);
        const QJsonObject video{{"width",1920},{"height",1080},{"sample_count",60},
            {"quality_scope","sampled_full_visible_frames"},{"complete",false},
            {"duration_estimate_seconds",60.123},{"container_bitrate_estimate_bps",1800000},
            {"temporal_quality",QJsonObject{{"sample_period_ms",1000},{"scope","sample_domain_not_frame_cadence"}}}};
        const auto video_text=library_report_format::display(video,"video");
        for(const auto& expected:QStringList{"Resolution: 1920 x 1080 px","Estimated duration: 60.12 s","Estimated container bitrate: 1800 kb/s",
            "Sampling interval: 1,000 ms","Coverage: Sampled frames","Analysis: Incomplete"})
            if(!video_text.contains(expected))return fail(__LINE__,"video report readability",video_text);
        const QJsonObject sample_page{{"index",0},{"bits",16},{"sample_format",1},
            {"statistics",QJsonArray{QJsonObject{{"mean",65534.5}}}}};
        const QJsonObject native_precision{{"pages",QJsonArray{sample_page}}};
        const auto precision=library_report_format::display(QJsonObject{{"native_precision",native_precision}},"precision");
        if(!precision.contains("Sample depth: 16 bit")||!precision.contains("Mean: 65534.5"))
            return fail(__LINE__,"native precision presentation",precision);
        const auto color=library_report_format::display(QJsonObject{{"sample_domain","icc_srgb_prequantization"},
            {"color_managed",true},{"frames",QJsonArray{QJsonObject{{"index",0},{"color_domain",2},{"mean_alpha",.5}}}}},"color");
        if(!color.contains("ICC to sRGB")||!color.contains("Mean opacity: 50%")||color.contains("Color managed"))
            return fail(__LINE__,"color report readability",color);
    }
    {
            const QString digest(64,'a');
            const QJsonObject native{{"review_only",true},{"complete",false},{"mutation_authorized",false},{"source_sha256",digest}};
            if(!analysis_review::accepted(native,digest)||analysis_review::accepted(native,QString(64,'b'))||analysis_review::archive_category("sequence"))return fail(__LINE__,"native evidence policy");
            const QJsonObject frame{{"sample",0},{"time_ms",120},{"rgb_hex",QString(32*32*3*2,'a')}};
            const QJsonObject evidence{{"review_only",true},{"period_ms",1000},{"first",0},
                {"more",false},{"width",32},{"height",32},{"source_sha256",digest},
                {"frames",QJsonArray{frame}}};
            const auto bytes=QJsonDocument(evidence).toJson(QJsonDocument::Compact);
            video_contact::Page page;
            if(!video_contact::parse(bytes,digest,0,page)||page.frames.size()!=1||page.frames[0].image.size()!=QSize(32,32)||
                video_contact::parse(bytes,QString(64,'b'),0,page)||video_contact::parse(bytes,digest,12,page))
                return fail(__LINE__,"contact page identity and geometry");
            auto invalid=evidence;invalid["frames"]=QJsonArray{QJsonObject{{"sample",0},{"time_ms",120},{"rgb_hex",QString(4,'a')}}};
            if(video_contact::parse(QJsonDocument(invalid).toJson(),digest,0,page))return fail(__LINE__,"contact page truncated pixels");
        }
        if(!desktop_frame::rounded_state(Qt::WindowNoState)||
            desktop_frame::rounded_state(Qt::WindowMaximized)||
            desktop_frame::rounded_state(Qt::WindowFullScreen))return fail(__LINE__,"window corner state policy");
        for(const QSize& dimensions:{QSize(1000,650),QSize(1280,760),QSize(1920,1080)}){
            const auto shape=desktop_frame::rounded_region(dimensions);
            const int right=dimensions.width()-1,bottom=dimensions.height()-1;
            if(shape.isEmpty()||shape.contains(QPoint(0,0))||shape.contains(QPoint(right,0))||
                shape.contains(QPoint(0,bottom))||shape.contains(QPoint(right,bottom))||
                !shape.contains(QPoint(dimensions.width()/2,0))||
                !shape.contains(QPoint(0,dimensions.height()/2))||
                !shape.contains(QPoint(dimensions.width()/2,dimensions.height()/2)))
                return fail(__LINE__,"rounded window fallback geometry");
        }
        auto* pages=findChild<QStackedWidget*>("desktopPages");
        if(!pages||pages->count()!=first_service_page_+ServiceCount||pages->currentIndex()!=7||findChild<QListWidget*>("desktopNavigation")||findChild<QWidget*>("rail"))return fail(__LINE__, "single sidebar startup");
        const QStringList page_names{"overviewPage","duplicateReviewPage","imageAnalysisPage","audioAnalysisPage","fileOperationsPage","workspacePage","libraryPage","homePage"};
        const QList<QStringList> action_names{
            {"chooseLibrary","openSettings","openDashboardReview","overviewArchive"},
            {"openReview","comparePreviews","selectedQuality","keeperRecommendations","archiveSelected","archiveExactGroup"},
            {"imageHeatmaps"},
            {"scanAudioLibrary","openAudioEvidence","advancedAudio"},
            {"batchRename","undoRename","undoArchive","recoveryStatus","crossVolumePlan","crossVolumeOperation"},
            {"initializeWorkspace","initializeQuarantine","openDiagnostics","settingsRefreshNativeIndex","settingsRebuildNativeIndex","settingsSemanticPrepare","settingsSemanticVerify"},
            {},
            {"homeRefreshDashboard","homeCancelScan"}
        };
        for(int i=0;i<page_names.size();++i){
            pages->setCurrentIndex(i);
            auto* current=pages->currentWidget();
            if(!current||pages->currentIndex()!=i||current->objectName()!=page_names[i])return fail(__LINE__, "page identity");
            for(const auto& name:action_names[i])
                if(!current->findChild<QPushButton*>(name))return fail(__LINE__, "required page control");
        }
        if(!pages->widget(5)->findChild<QWidget*>("settingsPrivacy")||
            !pages->widget(5)->findChild<QPushButton*>("accessAllow")||
            !pages->widget(5)->findChild<QPushButton*>("accessRevoke"))
            return fail(__LINE__,"Inline privacy controls");
        auto* setting_sections=pages->widget(5)->findChild<QStackedWidget*>("settingsPages");
        if(!setting_sections||setting_sections->count()!=6||pages->widget(5)->findChild<QScrollArea*>("settingsScroll"))
            return fail(__LINE__,"Fixed settings sections");
        if(!HomePage::access_dialog_self_test())return fail(__LINE__,"Quick Scan inline consent and default-deny controls");
        if(!HomePage::storage_dashboard_self_test())return fail(__LINE__,"Storage dashboard charts, volume selection and privacy reset");
#ifdef Q_OS_WIN
        {
            const QJsonObject grant{{"schema",1},{"generation",QUuid::createUuid().toString(QUuid::WithoutBraces)},
                {"roots",QJsonObject{{"C:/Fixture/Images","volume-a|serial|directory"}}}};
            const auto request=quick_scan_authority::request(grant,{"C:/Fixture/Images"});
            if(!quick_scan_authority::authorized(request,grant)||
                !quick_scan_authority::request(grant,{"C:/Fixture/Other"}).isEmpty()||
                quick_scan_authority::authorized(request,QJsonObject{}))
                return fail(__LINE__,"Quick Scan authorization boundary");
            auto stale=request;stale["issued"]=QDateTime::currentMSecsSinceEpoch()-31000;
            auto replaced=request;replaced["roots"]=QJsonObject{{"C:/Fixture/Images","volume-b|serial|directory"}};
            auto rotated=grant;rotated["generation"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
            if(quick_scan_authority::authorized(stale,grant)||quick_scan_authority::authorized(replaced,grant)||
                quick_scan_authority::authorized(request,rotated))
                return fail(__LINE__,"Quick Scan expiry, volume replacement and revocation");
            const auto plaintext=QJsonDocument(grant).toJson(QJsonDocument::Compact);
            const auto sealed=quick_scan_authority::protect(plaintext,true);
            if(sealed.isEmpty()||sealed.contains("C:/Fixture/Images")||quick_scan_authority::protect(sealed,false)!=plaintext)
                return fail(__LINE__,"Quick Scan DPAPI grant protection");
            auto corrupt=sealed;corrupt[corrupt.size()/2]=static_cast<char>(corrupt.at(corrupt.size()/2)^1);
            if(!quick_scan_authority::protect(corrupt,false).isEmpty())
                return fail(__LINE__,"Quick Scan rejects altered grant");
            QProcess isolated;
            isolated.start(QCoreApplication::applicationFilePath(),{"--quick-scan-isolation-probe"});
            if(!isolated.waitForStarted(3000)||!isolated.waitForFinished(20000)||isolated.exitStatus()!=QProcess::NormalExit||isolated.exitCode()!=0)
                return fail(__LINE__,"Quick Scan restricted worker and job qualification",QString::number(isolated.exitCode()));
            const auto isolation=QJsonDocument::fromJson(isolated.readAllStandardOutput()).object();
            const auto denial_code=[](qint64 code){return code==10013||code==10061||code==10060;};
            if(isolation.value("probe")!="restricted-job-and-dpapi"||!isolation.value("network_isolated").toBool()||
                !isolation.value("classifier_verified").toBool()||!isolation.value("live_loopback_control").toBool()||
                !denial_code(isolation.value("ipv4_denial_code").toInteger(-1))||
                !denial_code(isolation.value("ipv6_denial_code").toInteger(-1)))
                return fail(__LINE__,"Quick Scan AppContainer and live network denial");
            QTemporaryDir scan_fixture;
            if(!scan_fixture.isValid())return fail(__LINE__,"quick scan fixture");
            const auto root=QDir::cleanPath(QDir::fromNativeSeparators(scan_fixture.path()));
            const auto write=[&](const QString& name,qint64 size){
                QFile file(scan_fixture.filePath(name));
                return file.open(QIODevice::WriteOnly)&&file.resize(size);
            };
            if(!QDir(root).mkdir("nested")||!write("first.PNG",11)||!write("nested/clip.mp4",17)||
                !write("song.mp3",23)||!write("ignored.txt",29)||!write("hidden.png",31))
                return fail(__LINE__,"quick scan metadata fixtures");
            const auto hidden=QDir::toNativeSeparators(scan_fixture.filePath("hidden.png")).toStdWString();
            if(!SetFileAttributesW(hidden.c_str(),FILE_ATTRIBUTE_HIDDEN))
                return fail(__LINE__,"quick scan hidden fixture");
            QTemporaryDir outside;
            if(!outside.isValid())return fail(__LINE__,"quick scan outside fixture");
            QFile secret(outside.filePath("outside.png"));
            if(!secret.open(QIODevice::WriteOnly)||!secret.resize(4096))return fail(__LINE__,"outside metadata fixture");
            secret.close();
            const auto junction=QDir::toNativeSeparators(scan_fixture.filePath("junction"));
            QProcess link;
            link.start("cmd.exe",{"/d","/c","mklink","/J",junction,QDir::toNativeSeparators(outside.path())});
            if(!link.waitForStarted(3000)||!link.waitForFinished(5000)||link.exitCode()!=0)
                return fail(__LINE__,"create directory junction fixture",QString::fromLocal8Bit(link.readAllStandardError()));
            const auto preserved=evidence_hash(scan_fixture.filePath("first.PNG"));
            const bool correct=quick_scan::self_test(root);
            const bool removed=RemoveDirectoryW(junction.toStdWString().c_str())!=FALSE;
            SetFileAttributesW(hidden.c_str(),FILE_ATTRIBUTE_NORMAL);
            if(!removed||!QFileInfo::exists(outside.filePath("outside.png")))return fail(__LINE__,"junction target preserved");
            if(!correct||preserved!=evidence_hash(scan_fixture.filePath("first.PNG"))||
                !quick_scan::scan({root}).isEmpty()||quick_scan::allowed(root,{})||!quick_scan::allowed(root,{root})||
                !quick_scan::contains_path("E:/","E:/Media")||quick_scan::contains_path("E:/Media","E:/MediaBackup")||
                quick_scan::fixed_path("C:/")||quick_scan::fixed_path("//server/share/folder"))
                return fail(__LINE__,"quick scan counts, exclusions, source preservation and scope denial");
            // A scanner handle must not block ordinary rename or attribute
            // access; the same old handle must not acquire a replacement tree.
            {
                const auto original=root+"/nested",moved=root+"/renamed";
                const auto original_native=quick_scan::extended(original).toStdWString();
                const auto moved_native=quick_scan::extended(moved).toStdWString();
                const quick_scan::Handle held(CreateFileW(original_native.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,
                    quick_scan::directory_sharing,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                const auto identity=quick_scan::directory_identity(held.value,original);
                if(identity.isEmpty()||!MoveFileExW(original_native.c_str(),moved_native.c_str(),0))
                    return fail(__LINE__,"Quick Scan shared directory rename");
                if(quick_scan::same_path(held.value,original)||!QDir(root).mkdir("nested"))
                    return fail(__LINE__,"Quick Scan renamed handle retains identity");
                QString replacement;
                {
                    const quick_scan::Handle replacement_handle(CreateFileW(original_native.c_str(),FILE_READ_ATTRIBUTES,
                        quick_scan::directory_sharing,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                    replacement=quick_scan::directory_identity(replacement_handle.value,original);
                }
                quick_scan::Totals changed;changed.clock.start();changed.root_identity=identity;
                quick_scan::enumerate(original,changed,0);
                const bool safe=!replacement.isEmpty()&&replacement!=identity&&changed.identity_changed&&changed.files[1]==0;
                if(!QDir(root).rmdir("nested")||!MoveFileExW(moved_native.c_str(),original_native.c_str(),0)||!safe)
                    return fail(__LINE__,"Quick Scan concurrent replacement denied");
                const quick_scan::Handle writer(CreateFileW(original_native.c_str(),FILE_WRITE_ATTRIBUTES,
                    quick_scan::directory_sharing,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr));
                if(writer.value==INVALID_HANDLE_VALUE)return fail(__LINE__,"Quick Scan concurrent directory access");
            }
            quick_scan::IoAdmission io;
            QElapsedTimer pace;pace.start();
            for(int i=0;i<6;++i)if(!io.admit(65536))return fail(__LINE__,"Quick Scan I/O admission");
            if(pace.nsecsElapsed()<5*quick_scan::IoAdmission::interval_ns||io.operations!=6||io.query_bytes!=6*65536)
                return fail(__LINE__,"Quick Scan request pacing");
            io.operations=quick_scan::IoAdmission::max_operations;
            if(io.admit(0))return fail(__LINE__,"Quick Scan global operation budget");
            quick_scan::IoAdmission byte_limit;byte_limit.query_bytes=quick_scan::IoAdmission::max_query_bytes-1;
            if(byte_limit.admit(2))return fail(__LINE__,"Quick Scan global buffer budget");
            quick_scan::Totals large;
            large.accumulate(1,quick_scan::Totals::large_threshold-1);
            large.accumulate(2,quick_scan::Totals::large_threshold);
            large.accumulate(3,quick_scan::Totals::large_threshold+1);
            if(large.large_files!=2||large.large_bytes!=2*quick_scan::Totals::large_threshold+1||
                large.json().value("large_files").toInteger()!=2)
                return fail(__LINE__,"Quick Scan large media threshold");
            quick_scan::Totals histogram;
            for(unsigned family=1;family<=3;++family){
                histogram.accumulate(family,0);
                for(const auto boundary:quick_scan::size_limits){
                    histogram.accumulate(family,boundary-1);
                    histogram.accumulate(family,boundary);
                }
            }
            const auto histogram_report=histogram.json();
            if(!quick_scan::valid_size_distribution(histogram_report))return fail(__LINE__,"Quick Scan histogram totals");
            for(std::size_t family=0;family<3;++family){
                for(std::size_t band=0;band<quick_scan::size_band_count;++band){
                    const quint64 expected=band+1==quick_scan::size_band_count?1u:2u;
                    if(histogram.distribution.counts[family][band]!=expected)return fail(__LINE__,"Quick Scan histogram boundaries");
                }
            }
            quick_scan::SizeDistribution merged;
            if(!merged.merge(histogram.distribution)||!merged.merge(histogram.distribution)||
                merged.counts[0][0]!=4||merged.sizes[2][5]!=2*quick_scan::size_limits.back())
                return fail(__LINE__,"Quick Scan histogram multi-root merge");
            auto invalid_histogram=histogram_report;invalid_histogram["large_bytes"]=0;
            if(quick_scan::valid_size_distribution(invalid_histogram))return fail(__LINE__,"Quick Scan histogram rejects inconsistent large-file size");
            invalid_histogram=histogram_report;invalid_histogram["size_distribution"]=QJsonArray{};
            if(quick_scan::valid_size_distribution(invalid_histogram))return fail(__LINE__,"Quick Scan histogram rejects absent buckets");
            quick_scan::Totals bounded;bounded.clock.start();bounded.remaining=2;
            if(!bounded.budget()||!bounded.budget()||bounded.budget()||!bounded.bounded||
                !(quick_scan::excluded&FILE_ATTRIBUTE_OFFLINE)||!(quick_scan::excluded&0x00400000u))
                return fail(__LINE__,"Quick Scan budget and cloud exclusions");
            QProcess denied;
            denied.start(QCoreApplication::applicationFilePath(),{"--quick-scan",root});
            if(!denied.waitForStarted(3000)||!denied.waitForFinished(5000)||denied.exitStatus()!=QProcess::NormalExit||
                denied.exitCode()==0||!denied.readAllStandardOutput().isEmpty())
                return fail(__LINE__,"quick scan helper rejects unauthorized scope");
            QProcess direct;
            direct.start(QCoreApplication::applicationFilePath(),{"--quick-scan-worker"});
            direct.closeWriteChannel();
            if(!direct.waitForStarted(3000)||!direct.waitForFinished(5000)||direct.exitCode()==0||!direct.readAllStandardOutput().isEmpty())
                return fail(__LINE__,"Quick Scan refuses ordinary-token direct worker launch");
        }
#endif
        pages->setCurrentIndex(6);
        {
            const auto fixtureParent=qEnvironmentVariable("MEDIA_CI_WORKSPACE_PARENT",QDir::tempPath());
            QTemporaryDir inputs(QDir(fixtureParent).filePath("qt-advanced-XXXXXX"));
            if(!inputs.isValid())return fail(__LINE__,"advanced analysis fixture");
            const auto saved_workspace=workspace_->text(),saved_library=library_->text();
            const auto savedBin=bin_->text(),savedPython=python_->text(),savedRepo=repo_->text();
            const auto savedModel=model_->text(),savedDigest=sha_->text(),savedDimensions=model_dimensions_->currentText();
            const auto source=inputs.filePath("library"),privateWorkspace=inputs.filePath("workspace");
            if(!QDir().mkpath(source))return fail(__LINE__,"advanced analysis source directory");
            bin_->setText(QCoreApplication::applicationDirPath());
            library_->setText(source);library_view_->set_library(source);
            workspace_->setText(source);
            select_service(VideoService);
            service_run(VideoService);
            if(service_active_||process_.state()!=QProcess::NotRunning||
                services_[VideoService].status->text()!="Workspace must be separate from the Library folder")
                return fail(__LINE__,"analysis workspace rejects overlap");
            workspace_->setText(privateWorkspace);
            const QList<QStringList> expectedWorkflows{
                {"native-video-summary","stream","edits","variable"},{"spectral","channel","audioedit"}
            };
            for(int medium=VideoService;medium<=AudioService;++medium){
                auto& view=services_[medium];select_service(medium);
                for(int op=0;op<view.operation->count();++op){
                    view.operation->setCurrentIndex(op);select_service(medium);
                    auto* configuration=view.results->currentWidget();
                    auto* choices=configuration?configuration->findChild<QComboBox*>("analysisWorkflow"):nullptr;
                    auto* analyze=configuration?configuration->findChild<QPushButton*>("advancedServiceRun"):nullptr;
                    auto* trusted=configuration?configuration->findChild<QCheckBox*>("advancedTrustedInputs"):nullptr;
                    if(!configuration||!choices||!choices->isHidden()||choices->count()!=1||
                        choices->currentData().toString()!=expectedWorkflows[medium-VideoService][op]||
                        !analyze||!analyze->isHidden()||!trusted||trusted->isChecked()||!view.operation->isHidden())
                        return fail(__LINE__,"direct analysis configuration");
                    if(medium==AudioService&&op==0){
                        service_run(medium);
                        if(service_active_||process_.state()!=QProcess::NotRunning||view.status->text()!="Confirm trusted PCM input")
                            return fail(__LINE__,"spectral analysis requires trusted PCM");
                    }
                }
                while(view.results->count()){auto* old=view.results->widget(0);view.results->removeTab(0);delete old;}
                view.operation->setCurrentIndex(0);
            }
            workspace_->setText(saved_workspace);library_->setText(saved_library);
            bin_->setText(savedBin);python_->setText(savedPython);repo_->setText(savedRepo);
            model_->setText(savedModel);sha_->setText(savedDigest);model_dimensions_->setCurrentText(savedDimensions);
            update_semantic_settings();pages->setCurrentIndex(6);
        }
#ifdef MEDIA_AUDIO_PLAYBACK
        if(!pages->widget(3)->findChild<QPushButton*>("audioAudition"))return fail(__LINE__, "optional audio audition control");
#endif
        if(pages->widget(6)->findChild<QLabel*>("pageTitle")||pages->widget(6)->findChild<QPushButton*>("libraryUp"))return fail(__LINE__,"clean library workspace");
        auto* diagnostics=pages->widget(5)->findChild<QWidget*>("settingsDiagnosticsPage");
        auto* queue=findChild<QListWidget*>("overviewQueue");
        auto* folders=findChild<QListWidget*>("folderNavigation");
        if(!pages->widget(1)->isAncestorOf(groups_)||!log_->isReadOnly()||!panel_->isAncestorOf(log_)||
            !diagnostics||!diagnostics->isAncestorOf(log_)||diagnostics->isVisible()||findChild<QDialog*>("diagnosticsDialog")||
            !task_state_->isHidden()||findChild<QStatusBar*>()||!queue||!folders||!folders->isVisible()||
            folders->count()!=8+library_disk_paging::slice(home_->volumes(),0).size()||findChildren<QListWidget*>("folderNavigation").size()!=1||
            !(windowFlags()&Qt::FramelessWindowHint)||!findChild<QFrame*>("appHeader")||
            !findChild<QToolButton*>("windowMinimize")||!findChild<QToolButton*>("windowMaximize")||
            !findChild<QToolButton*>("windowClose")||findChild<QLineEdit*>("overviewSearch")||
            !findChild<QToolButton*>("commandAnalysis"))return fail(__LINE__, "desktop shell invariants");
        show_diagnostics();
        if(pages->currentIndex()!=5||
            setting_sections->currentWidget()!=diagnostics||
            !diagnostics->isVisible()||
            folders->currentRow()!=5||
            !log_->isVisible())
            return fail(__LINE__,"Inline diagnostics navigation");

        pages->setCurrentIndex(6);
        if(diagnostics->isVisible())
            return fail(__LINE__,"Diagnostics workspace visibility");

        if(!library_view_||library_view_->mode()!=LibraryView::Mode::All||folders->currentRow()!=1||
            folders->count()!=8+library_disk_paging::slice(home_->volumes(),0).size())return fail(__LINE__,"library sidebar structure");
        const QStringList library_labels{"COLLECTION","All media","Images","Videos","Audio","DISKS"};
        for(qsizetype row=0;row<library_labels.size();++row){
            if(folders->item(static_cast<int>(row))->text()!=library_labels[row])return fail(__LINE__,"library sidebar labels");
        }
        // Deterministic boundary coverage independent of host disk count.
        for(const int count:{0,1,6,7,12,13,26}){
            QJsonArray fixtureDisks;for(int i=0;i<count;++i)fixtureDisks.append(i);
            const int pagesCount=qMax(1,(count+5)/6);
            if(library_disk_paging::page_count(count)!=pagesCount||library_disk_paging::clamp(-1,count)!=0||library_disk_paging::clamp(pagesCount,count)!=pagesCount-1)return fail(__LINE__,"disk paging boundaries");
            int observed=0;
            for(int diskPage=0;diskPage<pagesCount;++diskPage){
                const auto slice=library_disk_paging::slice(fixtureDisks,diskPage);
                if(slice.size()!=qMin(6,count-observed))return fail(__LINE__,"six disks per page");
                for(const auto& disk:slice){if(disk.toInt()!=observed++)return fail(__LINE__,"disk paging coverage and order");}
            }
            if(observed!=count)return fail(__LINE__,"all disks reachable");
        }
        const int filterRow=folders->count()-2;
        if(folders->item(filterRow)->text()!="PATH"||!findChild<QPushButton*>("libraryUseCurrentPath")||!findChild<QLabel*>("libraryScopePath"))return fail(__LINE__,"Library path selection");
        for(int row:{2,3,4,1}){
            folders->setCurrentRow(row);
            if(library_view_->mode()!=static_cast<LibraryView::Mode>(folders->item(row)->data(Qt::UserRole+1).toInt())||!folders->item(row)->data(Qt::UserRole+4).toBool())return fail(__LINE__,"library mode dispatch");
        }
#ifdef Q_OS_WIN
        // Real storage discovery, followed by disk/category navigation. No
        // authorization changes or recursive Quick Scan are performed here.
        home_->refresh();
        QElapsedTimer diskDeadline;diskDeadline.start();
        while(home_->busy()&&diskDeadline.elapsed()<15000){QEventLoop loop;QTimer::singleShot(25,&loop,&QEventLoop::quit);loop.exec();}
        const auto volumes=home_->volumes();
        if(home_->busy()||volumes.isEmpty()||folders->count()!=8+library_disk_paging::slice(volumes,0).size())return fail(__LINE__,"live disk sidebar discovery");
        const int totalPages=library_disk_paging::page_count(static_cast<int>(volumes.size()));
        for(int diskPage=0;diskPage<totalPages;++diskPage){
            const auto slice=library_disk_paging::slice(volumes,diskPage);
            if(folders->count()!=8+slice.size()||folders->property("libraryDiskPage").toInt()!=diskPage)return fail(__LINE__,"live disk page size");
            for(qsizetype i=0;i<slice.size();++i){
                if(folders->item(static_cast<int>(i)+6)->data(Qt::UserRole+2).toString()!=slice[i].toObject().value("root").toString())return fail(__LINE__,"disk sidebar matches storage worker");
            }
            auto* pager=folders->itemWidget(folders->item(5));
            auto* pagerNext=pager?pager->findChild<QToolButton*>("libraryDiskNext"):nullptr;
            auto* pagerPrevious=pager?pager->findChild<QToolButton*>("libraryDiskPrevious"):nullptr;
            if(totalPages==1){if(pagerNext||pagerPrevious)return fail(__LINE__,"hide disk pager for a single page");}
            else{
                if(!pagerNext||!pagerPrevious||pagerNext->isEnabled()!=(diskPage+1<totalPages)||pagerPrevious->isEnabled()!=(diskPage>0))return fail(__LINE__,"live disk pager endpoints");
                if(diskPage+1<totalPages){pagerNext->click();QCoreApplication::processEvents();}
            }
        }
        for(int diskPage=totalPages-1;diskPage>0;--diskPage){
            auto* pager=folders->itemWidget(folders->item(5));
            auto* pagerPrevious=pager?pager->findChild<QToolButton*>("libraryDiskPrevious"):nullptr;
            if(!pagerPrevious||!pagerPrevious->isEnabled())return fail(__LINE__,"return to first disk page");
            pagerPrevious->click();QCoreApplication::processEvents();
        }
        const auto previousLibrary=library_->text();
        folders->setCurrentRow(2);folders->setCurrentRow(6);
        const auto diskRoot=volumes[0].toObject().value("root").toString();
        if(library_->text()!=diskRoot||library_view_->mode()!=LibraryView::Mode::Images||!folders->item(2)->data(Qt::UserRole+4).toBool()||!folders->item(6)->data(Qt::UserRole+4).toBool())return fail(__LINE__,"disk and collection independent selection");
        folders->setCurrentRow(1);
        if(library_->text()!=diskRoot||library_view_->mode()!=LibraryView::Mode::All||!folders->item(6)->data(Qt::UserRole+4).toBool())return fail(__LINE__,"All media retains selected disk");
        library_->setText(previousLibrary);
#endif
        if(!LibraryView::patterns(LibraryView::Mode::Images).contains("*.png")||LibraryView::patterns(LibraryView::Mode::Images).contains("*.mp4")||
            !LibraryView::patterns(LibraryView::Mode::Videos).contains("*.mp4")||!LibraryView::patterns(LibraryView::Mode::Audio).contains("*.wav")||
            !LibraryView::patterns(LibraryView::Mode::Images).contains("*.jxr")||!LibraryView::patterns(LibraryView::Mode::Images).contains("*.cr3")||
            !LibraryView::patterns(LibraryView::Mode::Audio).contains("*.flac")||!LibraryView::patterns(LibraryView::Mode::Audio).contains("*.mka"))return fail(__LINE__,"library type filters");
        if(!findChild<QFrame*>("workspaceSurface")||!findChild<QWidget*>("workspaceBand"))return fail(__LINE__,"rounded workspace surface");
        auto* ribbon=findChild<QFrame*>("commandRibbon");
        if(!ribbon||findChild<QFrame*>("menuRow"))return fail(__LINE__, "single ribbon");
        auto* libraryTools=findChild<QWidget*>("libraryToolbar");
        if(!libraryTools||!ribbon->isAncestorOf(libraryTools)||libraryTools->isHidden()||!libraryTools->findChild<QLabel*>("libraryCurrentPath")||!libraryTools->findChild<QToolButton*>("librarySort")||!libraryTools->findChild<QToolButton*>("libraryArrangement"))return fail(__LINE__,"Library ribbon controls");
        const QStringList command_names{"Home","Library","Scan","Review","Analysis","Archive","Rename","Recovery","Settings"};
        QList<QToolButton*> commands;
        if(!ribbon->layout())return fail(__LINE__,"ribbon layout");
        for(int index=0;index<ribbon->layout()->count();++index){
            auto* item=ribbon->layout()->itemAt(index);
            if(item){if(auto* command=qobject_cast<QToolButton*>(item->widget()))commands.push_back(command);}
        }
        if(commands.size()!=command_names.size()||ribbon->findChildren<QFrame*>("ribbonDivider",Qt::FindDirectChildrenOnly).size()!=3)return fail(__LINE__, "ribbon command and divider counts");
        // Validate the actual platform font before testing fitted labels.
        // A dummy box font can return plausible advances yet invalid ink bounds.
        const auto* firstCommand=dynamic_cast<RibbonButton*>(commands.first());
        if(!firstCommand)return fail(__LINE__,"ribbon font probe component");
        const auto font=firstCommand->command_label_font();
        const auto rawFont=QRawFont::fromFont(font);
        const auto glyphs=rawFont.isValid()?rawFont.glyphIndexesForString("Home Library Settings"):QList<quint32>{};
        bool glyphsValid=!glyphs.isEmpty();for(const auto glyph:glyphs)if(glyph==0)glyphsValid=false;
        const QFontMetricsF fontMetrics(font,firstCommand);
        if(!rawFont.isValid()||!glyphsValid||fontMetrics.height()<8||fontMetrics.height()>18||fontMetrics.horizontalAdvance("Home")<12||fontMetrics.horizontalAdvance("Home")>64)
            return fail(__LINE__,"real platform UI font",QString("platform=%1 fontdir=%2 family=%3 resolved=%4 families=%5 height=%6 homeWidth=%7 glyphs=%8").arg(QGuiApplication::platformName()).arg(qEnvironmentVariable("QT_QPA_FONTDIR")).arg(font.family()).arg(rawFont.familyName()).arg(QFontDatabase::families().size()).arg(fontMetrics.height()).arg(fontMetrics.horizontalAdvance("Home")).arg(glyphs.size()));
        for(auto* button:commands)button->ensurePolished();
        ribbon->layout()->activate();QCoreApplication::processEvents();
        for(int i=0;i<command_names.size();++i){
            auto* button=commands[i];
            if(button->text()!=command_names[i]||button->icon().isNull()||button->iconSize()!=QSize(26,26))return fail(__LINE__, "ribbon label and icon");
            const auto* component=dynamic_cast<RibbonButton*>(button);
            const auto diagnostic=QString("%1 size=%2x%3 min=%4x%5 max=%6x%7 focus=%8").arg(button->text()).arg(button->width()).arg(button->height()).arg(button->minimumWidth()).arg(button->minimumHeight()).arg(button->maximumWidth()).arg(button->maximumHeight()).arg(static_cast<int>(button->focusPolicy()));
            if(!component)return fail(__LINE__,"rounded ribbon component type",diagnostic);
            if(button->size()!=QSize(76,66)||button->minimumSize()!=QSize(76,66)||button->maximumSize()!=QSize(76,66))return fail(__LINE__,"fixed ribbon dimensions",diagnostic);
            if(button->focusPolicy()!=Qt::StrongFocus)return fail(__LINE__,"ribbon keyboard focus",diagnostic);
            const auto bounds=component->command_label_bounds();
            const auto scale=component->command_label_scale();
            const auto actualWidth=bounds.width()*scale;
            if(component->command_label_font().pixelSize()!=12||!component->command_label_fits()||
                scale<0.85||scale>1||actualWidth>button->width()-12+0.01||
                (bounds.width()<=button->width()-12&&scale!=1.0)||
                (bounds.width()>button->width()-12&&qAbs(actualWidth-(button->width()-12))>0.01))
                return fail(__LINE__,"full ribbon label fits actual paint rectangle",diagnostic+QString(" rawWidth=%1 fittedWidth=%2 textHeight=%3 scale=%4 available=%5x%6").arg(bounds.width()).arg(actualWidth).arg(bounds.height()).arg(scale).arg(button->width()-12).arg(button->height()-button->iconSize().height()-22));
            if(button->menu())return fail(__LINE__,"ribbon command must open an inline workspace");
        }
        // Force the fallback-fit path even on a machine with normal fonts.
        {
            RibbonButton wideLabel;wideLabel.setText("Complete command label");
            const auto bounds=wideLabel.command_label_bounds();
            const auto scale=wideLabel.command_label_scale();
            if(bounds.width()<=64||scale<=0||scale>=1||qAbs(bounds.width()*scale-64)>0.01||
                !wideLabel.command_label_fits()||wideLabel.size()!=QSize(76,66)||
                wideLabel.text()!="Complete command label")return fail(__LINE__,"wide fallback label fits without elision");
            QPixmap rendered(wideLabel.size());rendered.fill(Qt::transparent);wideLabel.render(&rendered);
            if(rendered.isNull())return fail(__LINE__,"wide fallback label paint");
        }
        auto* scanCommand=commands[2];
        if(scanCommand->menu())return fail(__LINE__,"Scan is a page, not a popup");
        const auto* sort=libraryTools->findChild<QToolButton*>("librarySort");
        const auto* view=libraryTools->findChild<QToolButton*>("libraryArrangement");
        if(!sort||!view||sort->geometry().x()!=view->geometry().x()||sort->geometry().bottom()>=view->geometry().top())
            return fail(__LINE__,"vertically stacked ribbon context controls");
        scanCommand->click();
        if(pages->currentIndex()!=scan_page_index_||folders->count()!=6||!pages->currentWidget()->findChild<QPushButton*>("scanStart"))
            return fail(__LINE__,"Scan workspace and local navigation");
        const QStringList scanNames{"Exact Duplicates","Similar Media","Media Inventory","Semantic Classification"};
        for(int i=0;i<scanNames.size();++i){
            if(folders->item(i)->text()!=scanNames[i])return fail(__LINE__,"Scan sidebar command");
            folders->setCurrentRow(i);
            if(scan_kind_!=i||scan_title_->text()!=scanNames[i])return fail(__LINE__,"Scan sidebar dispatch");
        }
        {
            QTemporaryDir source;QTemporaryDir other;
            if(!source.isValid()||!other.isValid())return fail(__LINE__,"scan responsiveness fixtures");
            const auto saved=library_->text();
            const auto savedScope=use_current_path_;
            library_->setText(source.path());
            use_current_path_=true;update_scan_path();
            if(!scan_start_->isEnabled()||scan_path_->toolTip()!=QFileInfo(source.path()).canonicalFilePath())
                return fail(__LINE__,"Scan uses Library selection");
            scan_source_=library_view_->current_directory();scan_active_=true;update_scan_path();
            bool heartbeat=false,completed=false,responsive=false;
            QEventLoop loop;QTimer deadline;deadline.setSingleShot(true);
            connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);deadline.start(10000);
            start(QCoreApplication::applicationFilePath(),{"--scan-responsiveness-probe"},[&](const QByteArray&){
                completed=true;finish_scan("Completed");loop.quit();
            },[&](const QString&){loop.quit();});
            QTimer::singleShot(80,&loop,[&]{
                heartbeat=true;
                commands[1]->click();library_->setText(other.path());commands[2]->click();
                responsive=panel_->isEnabled()&&commands[1]->isEnabled()&&commands[2]->isEnabled()&&
                    process_.state()!=QProcess::NotRunning&&pages->currentIndex()==scan_page_index_&&
                    scan_root()==QFileInfo(source.path()).canonicalFilePath()&&
                    scan_path_->toolTip()==scan_root()&&!scan_start_->isEnabled();
            });
            loop.exec();
            if(process_.state()!=QProcess::NotRunning){process_.kill();process_.waitForFinished(5000);}
            if(scan_active_)finish_scan("Probe ended");
            library_->setText(saved);use_current_path_=savedScope;update_scan_path();
            if(!heartbeat||!completed||!responsive||!panel_->isEnabled())return fail(__LINE__,"responsive scan and immutable source");
        }
        {
            QTemporaryDir fixture;
            if(!fixture.isValid())return fail(__LINE__,"independent classification fixture");
            const auto semanticProbeLibrary=library_->text();const auto semanticProbeScope=use_current_path_;
            library_->setText(fixture.path());use_current_path_=true;
            pages->setCurrentIndex(scan_page_index_);folders->setCurrentRow(3);update_scan_path();
            const auto expectedSource=library_view_->current_directory();
            bool navigable=false,concurrent=false,foregroundComplete=false;
            QEventLoop loop;QTimer poll,deadline;poll.setInterval(25);deadline.setSingleShot(true);
            connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
            connect(&poll,&QTimer::timeout,&loop,[&]{
                if(!semantic_running_&&process_.state()==QProcess::NotRunning)loop.quit();
            });
            start_semantic_job(QCoreApplication::applicationFilePath(),{"--semantic-responsiveness-probe"},
                expectedSource,fixture.filePath("unpublished.sqlite"),QString(64,'a'));
            QTimer::singleShot(120,&loop,[&]{
                navigable=semantic_running_&&panel_->isEnabled()&&commands[3]->isEnabled()&&commands[4]->isEnabled()&&
                    commands[8]->isEnabled()&&!scan_start_->isEnabled()&&semantic_source_==expectedSource&&block_semantic_mutation();
                commands[8]->click();navigable=navigable&&pages->currentIndex()==5;
                start(QCoreApplication::applicationFilePath(),{"--scan-responsiveness-probe"},[&](const QByteArray&){
                    foregroundComplete=true;
                });
                concurrent=semantic_process_&&semantic_process_->state()!=QProcess::NotRunning&&process_.state()!=QProcess::NotRunning;
            });
            poll.start();deadline.start(10000);loop.exec();poll.stop();
            if(process_.state()!=QProcess::NotRunning){process_.kill();process_.waitForFinished(2000);}
            if(semantic_process_){semantic_process_->kill();semantic_process_->waitForFinished(2000);}
            if(semantic_validation_){semantic_validation_->wait();QCoreApplication::processEvents();}
            const bool valid=navigable&&concurrent&&foregroundComplete&&!semantic_running_&&
                semantic_done_==25&&semantic_total_==100&&semantic_actual_device_=="cuda"&&
                semantic_status_=="Invalid classification evidence"&&pages->currentIndex()==5&&panel_->isEnabled();
            library_->setText(semanticProbeLibrary);use_current_path_=semanticProbeScope;update_scan_path();
            if(!valid)return fail(__LINE__,"independent semantic job, real progress and concurrent foreground process");
            pages->setCurrentIndex(scan_page_index_);folders->setCurrentRow(3);
        }
        {
            QTemporaryDir fixture;
            if(!fixture.isValid())return fail(__LINE__,"semantic cancellation fixture");
            const bool wasVisible=isVisible();
            start_semantic_job(QCoreApplication::applicationFilePath(),{"--semantic-close-probe"},
                fixture.path(),fixture.filePath("unpublished.sqlite"),QString(64,'a'));
            QEventLoop loop;QTimer poll,deadline;poll.setInterval(20);deadline.setSingleShot(true);
            bool closeRequested=false,closeAccepted=false;
            connect(&poll,&QTimer::timeout,&loop,[&]{
                if(!closeRequested&&semantic_process_&&semantic_process_->state()==QProcess::Running){
                    QCloseEvent event;
                    closeEvent(&event);
                    closeRequested=true;
                    closeAccepted=semantic_close_pending_&&!isVisible()&&semantic_cancel_requested_&&!event.isAccepted();
                    // The actual client would quit after cleanup. The test
                    // deliberately keeps its event loop for later checks.
                    semantic_close_pending_=false;
                }
                if(!semantic_running_)loop.quit();
            });
            connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
            poll.start();deadline.start(8000);loop.exec();poll.stop();
            const bool cancelled=!semantic_running_&&!semantic_process_&&!semantic_job_&&
                semantic_status_=="Cancelled"&&!QFileInfo(fixture.filePath("unpublished.sqlite")).exists();
            if(semantic_process_){semantic_process_->kill();semantic_process_->waitForFinished(2000);}
            semantic_close_pending_=false;
            if(wasVisible)show();
            if(!closeRequested||!closeAccepted||!cancelled)return fail(__LINE__,"closing client cancels independent semantic process");
        }
        {
            // A long-running read-only scan must never trap the user in the
            // frameless window or leave its child process running after close.
            QTemporaryDir fixture;
            if(!fixture.isValid())return fail(__LINE__,"foreground scan cancellation fixture");
            const auto previousKind=scan_kind_;
            const auto previousSource=scan_source_;
            const bool wasVisible=isVisible();
            pages->setCurrentIndex(scan_page_index_);scan_kind_=1;scan_active_=true;
            scan_source_=fixture.path();refresh_scan_controls();
            start(QCoreApplication::applicationFilePath(),{"--scan-close-probe"},[](const QByteArray&){});
            QEventLoop loop;QTimer poll,deadline;poll.setInterval(20);deadline.setSingleShot(true);
            bool requested=false,accepted=false;
            connect(&poll,&QTimer::timeout,&loop,[&]{
                if(!requested&&process_.state()==QProcess::Running&&task_progress_done_==25&&task_progress_total_==100){
                    QCloseEvent event;closeEvent(&event);requested=true;
                    accepted=scan_close_pending_&&!isVisible()&&scan_cancel_requested_&&!event.isAccepted();
                    scan_close_pending_=false; // Keep the test event loop alive.
                }
                if(requested&&process_.state()==QProcess::NotRunning&&!scan_active_)loop.quit();
            });
            connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
            poll.start();deadline.start(8000);loop.exec();poll.stop();
            const bool cancelled=scan_status_->text()=="Cancelled"&&!scan_job_&&
                process_.state()==QProcess::NotRunning&&!scan_active_;
            if(process_.state()!=QProcess::NotRunning){process_.kill();process_.waitForFinished(2000);}
            scan_close_pending_=false;scan_kind_=previousKind;scan_source_=previousSource;
            if(wasVisible)show();
            if(!requested||!accepted||!cancelled)return fail(__LINE__,"closing client cancels foreground scan and reports progress");
        }
        {
            // Exercise the actual argument builder without a model download
            // or a modal dialog. Preserve settings-driven expert capabilities.
            QStringList options;QString error;
            auto* second=findChild<QCheckBox*>("settingsSecondaryEnabled");
            auto* precision=findChild<QCheckBox*>("settingsPrecisionEnabled");
            auto* strategy=findChild<QComboBox*>("settingsAdvancedSearchStrategy");
            auto* precisionStrategy=findChild<QComboBox*>("settingsPrecisionStrategy");
            if(!second||!precision||!strategy||!precisionStrategy||second->isChecked()||precision->isChecked())
                return fail(__LINE__,"expert defaults");
            if(!similarity_options(false,options,error)||options!=QStringList{"--mode","sparse"})
                return fail(__LINE__,"standard scan arguments");
            if(!similarity_options(true,options,error)||options!=QStringList{"--mode","reference"})
                return fail(__LINE__,"advanced scan default without prompt");
            strategy->setCurrentText("Sparse");precision->setChecked(true);precisionStrategy->setCurrentText("Sparse");
            if(!similarity_options(true,options,error)||!options.contains("--trusted-image-precision")||
                !options.contains("--image-precision-sparse")||options.value(1)!="sparse")
                return fail(__LINE__,"settings-driven expert precision");
            second->setChecked(true);
            if(similarity_options(true,options,error)||error.isEmpty())return fail(__LINE__,"invalid secondary model rejected inline");
            second->setChecked(false);precision->setChecked(false);strategy->setCurrentText("Reference");precisionStrategy->setCurrentText("Reference");
            if(!scan_metrics_||!scan_distribution_||!scan_export_||!scan_result_heading_||
                scan_evidence_->headerItem()->text(0)=="Property")return fail(__LINE__,"dedicated Scan result layout");
        }
        pages->setCurrentIndex(6);
        const auto* runtimeSettings=setting_sections->widget(3);
        if(!runtimeSettings->findChild<QPushButton*>("settingsRefreshNativeIndex")||
            !runtimeSettings->findChild<QPushButton*>("settingsRebuildNativeIndex"))
            return fail(__LINE__,"native index maintenance in Runtime & resources");
        if(findChild<QPushButton*>("homeOpenLibrary"))return fail(__LINE__,"no folder picker control");
        QCoreApplication::processEvents();QList<QRect> commandGeometry;for(auto* button:commands)commandGeometry<<button->geometry();
        findChild<QToolButton*>("commandHome")->click();
        if(pages->currentIndex()!=7||folders->count()!=0||folders->isVisible()||!libraryTools->isHidden())
            return fail(__LINE__,"home storage navigation");
        QCoreApplication::processEvents();for(int i=0;i<commands.size();++i)if(commands[i]->geometry()!=commandGeometry[i])return fail(__LINE__,"same command geometry across Home and Library");
        pages->setCurrentIndex(6);
        const auto originalWindowSize=size();
        resize(minimumWidth(),height());
        QCoreApplication::processEvents();
        if(!ribbon->rect().contains(QRect(libraryTools->mapTo(ribbon,QPoint(0,0)),libraryTools->size()))||
            commands.last()->geometry().right()>=libraryTools->mapTo(ribbon,QPoint(0,0)).x())return fail(__LINE__,"minimum width reserves contextual controls");
        for(auto* button:commands)if(button->size()!=QSize(76,66))return fail(__LINE__,"minimum width preserves command size");
        resize(originalWindowSize);QCoreApplication::processEvents();
        auto* hover_button=dynamic_cast<RibbonButton*>(commands.first());
        const auto settle_hover=[]{
            QEventLoop loop;
            QTimer::singleShot(210,&loop,&QEventLoop::quit);
            loop.exec();
        };
        QEnterEvent hover_enter(QPointF(12,12),QPointF(12,12),QPointF(12,12));
        QApplication::sendEvent(hover_button,&hover_enter);
        settle_hover();
        if(hover_button->hover_progress()<0.99)return fail(__LINE__,"ribbon hover transition");
        QEvent hover_leave(QEvent::Leave);
        QApplication::sendEvent(hover_button,&hover_leave);
        settle_hover();
        if(hover_button->hover_progress()>0.01)return fail(__LINE__,"ribbon hover reset");
        hover_button->setEnabled(false);
        QApplication::sendEvent(hover_button,&hover_enter);
        if(hover_button->hover_progress()!=0.0)return fail(__LINE__,"disabled ribbon hover");
        hover_button->setEnabled(true);
        QApplication::sendEvent(hover_button,&hover_leave);
        auto* archive_selected_action=required_control("archiveSelected");
        auto* archive_exact_action=required_control("archiveExactGroup");
        auto* keeper_advice_action=required_control("keeperRecommendations");
        auto* compare_button=findChild<QToolButton*>("commandAnalysis");
        if(!compare_button||!compare_button->isEnabled()||archive_selected_action->isEnabled()||
            archive_exact_action->isEnabled()||keeper_advice_action->isEnabled())return fail(__LINE__,"review actions require evidence");
        const QList<int> serviceRibbon{4,4,4,4,5,6,7};
        for(int serviceIndex=0;serviceIndex<ServiceCount;++serviceIndex){
            commands[serviceRibbon[serviceIndex]]->click();QCoreApplication::processEvents();
            const bool analysis=serviceIndex>=CompareService&&serviceIndex<=AudioService;
            if(analysis)folders->setCurrentRow(serviceIndex==CompareService?11:serviceIndex==ImageService?1:serviceIndex==VideoService?3:8);
            const auto& service=services_[serviceIndex];
            if(pages->currentIndex()!=first_service_page_+serviceIndex||!service.run||
                !service.results||!service.scope||!service.approve->isHidden()||
                folders->count()!=(analysis?12:service.operation->count()))
                return fail(__LINE__,"inline service workspace",commands[serviceRibbon[serviceIndex]]->text());
        }
        bool picker_opened=false;
        QTimer::singleShot(0,this,[&picker_opened]{
            for(auto* top:QApplication::topLevelWidgets()){
                if(top->objectName()=="libraryPicker"){
                    picker_opened=true;
                    if(auto* picker=qobject_cast<QDialog*>(top))picker->reject();
                }
            }
        });
        findChild<QToolButton*>("commandLibrary")->click();QCoreApplication::processEvents();
        if(pages->currentIndex()!=6||picker_opened)return fail(__LINE__,"Library navigation without picker");
        // Library navigation must not recursively enumerate disks or prompt for a source.
        QTemporaryDir navigationFixture;
        if(!navigationFixture.isValid()||!QDir(navigationFixture.path()).mkpath("nested/deep")||!QDir(navigationFixture.path()).mkpath("Development"))return fail(__LINE__,"manual folder navigation fixtures");
        for(const auto& path:QStringList{navigationFixture.filePath("notes.txt"),navigationFixture.filePath("nested/one.png"),navigationFixture.filePath("nested/deep/two.mp4"),navigationFixture.filePath("Development/resource.svg")}){
            QFile file(path);if(!file.open(QIODevice::WriteOnly))return fail(__LINE__,"manual folder fixture",path);
        }
        library_view_->set_library(navigationFixture.path());library_view_->select_mode(LibraryView::Mode::All);
        auto* navTree=library_view_->findChild<QTreeView*>("libraryFiles");
        auto* parentButton=findChild<QToolButton*>("libraryParentFolder");
        if(!navTree||!parentButton)return fail(__LINE__,"manual browser controls");
        const auto waitNames=[&](QStringList expected){
            expected.sort();
            QElapsedTimer deadline;deadline.start();
            do{
                QStringList names;const auto root=navTree->rootIndex();
                for(int row=0;row<navTree->model()->rowCount(root);++row)names<<navTree->model()->index(row,0,root).data().toString();
                names.sort();if(names==expected)return true;
                QEventLoop loop;QTimer::singleShot(25,&loop,&QEventLoop::quit);loop.exec();
            }while(deadline.elapsed()<5000);return false;
        };
        if(!waitNames({"Development","nested","notes.txt"})||parentButton->isEnabled())return fail(__LINE__,"unfiltered immediate directory");
        library_view_->select_mode(LibraryView::Mode::Images);
        if(!waitNames({"Development","nested"}))return fail(__LINE__,"folders remain visible under image filter");
        QModelIndex nested;
        for(int row=0;row<navTree->model()->rowCount(navTree->rootIndex());++row){const auto index=navTree->model()->index(row,0,navTree->rootIndex());if(index.data().toString()=="nested")nested=index;}
        if(!nested.isValid())return fail(__LINE__,"nested folder present");
        QMetaObject::invokeMethod(navTree,"doubleClicked",Qt::DirectConnection,Q_ARG(QModelIndex,nested));
        if(!waitNames({"deep","one.png"})||!parentButton->isEnabled())return fail(__LINE__,"enter folder without recursive flattening");
        parentButton->click();
        if(!waitNames({"Development","nested"})||parentButton->isEnabled())return fail(__LINE__,"return to parent folder");
        // Analysis shares the selected Library collection, not an independent file picker.
        {
            const auto folder=navigationFixture.filePath("nested");
            for(const auto& path:QStringList{QDir(folder).filePath("second.png"),QDir(folder).filePath("clip.mp4")}){
                QFile file(path);if(!file.open(QIODevice::WriteOnly))return fail(__LINE__,"Analysis collection fixture");
            }
            library_->setText(folder);library_view_->set_library(folder);library_view_->select_mode(LibraryView::Mode::Images);
            if(!waitNames({"deep","one.png","second.png"}))return fail(__LINE__,"Library path plus category filter");
            const auto sourcePath=QDir(folder).filePath("one.png");
            for(int row=0;row<navTree->model()->rowCount(navTree->rootIndex());++row){
                const auto index=navTree->model()->index(row,0,navTree->rootIndex());
                if(index.data().toString()=="one.png")navTree->selectionModel()->select(index,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
            }
            findChild<QToolButton*>("commandAnalysis")->click();QCoreApplication::processEvents();
            auto& imageView=services_[ImageService];auto* files=imageView.mediaFiles;
            const auto namesOf=[](QListView* view){
                QStringList names;
                if(view&&view->model())for(int row=0;row<view->model()->rowCount(view->rootIndex());++row)
                    names<<view->model()->index(row,0,view->rootIndex()).data().toString();
                names.sort();return names;
            };
            if(pages->currentIndex()!=first_service_page_+ImageService||!files||
                namesOf(files)!=QStringList{"one.png","second.png"}||!imageView.scope->text().endsWith("Images")||
                QDir::fromNativeSeparators(imageView.source->text())!=QDir::fromNativeSeparators(sourcePath)||
                files->selectionModel()->selectedRows(0).size()!=1)
                return fail(__LINE__,"Analysis inherits Library filtered file selection");
            folders->setCurrentRow(11);QCoreApplication::processEvents();
            auto& compareView=services_[CompareService];
            if(namesOf(compareView.mediaFiles)!=QStringList{"one.png","second.png"}||
                !compareView.mediaFiles->selectionModel()->hasSelection())
                return fail(__LINE__,"Compare inherits the same Library collection");
            for(int row=0;row<compareView.mediaFiles->model()->rowCount(compareView.mediaFiles->rootIndex());++row)
                compareView.mediaFiles->selectionModel()->select(compareView.mediaFiles->model()->index(row,0,compareView.mediaFiles->rootIndex()),QItemSelectionModel::Select);
            if(compareView.source->text().isEmpty()||compareView.reference->text().isEmpty()||compareView.source->text()==compareView.reference->text())
                return fail(__LINE__,"Compare selects two collection files");
            folders->setCurrentRow(3);QCoreApplication::processEvents();
            if(!namesOf(services_[VideoService].mediaFiles).isEmpty())
                return fail(__LINE__,"Analysis cannot broaden locked image category to video");
        }
        library_view_->set_library({});library_view_->select_mode(LibraryView::Mode::All);
        library_->clear();
        findChild<QToolButton*>("commandReview")->click();
        if(pages->currentIndex()!=1)return fail(__LINE__, "review navigation");
        auto* analysisCommand=findChild<QToolButton*>("commandAnalysis");
        if(!analysisCommand||findChild<QToolButton*>("commandCompare")||findChild<QToolButton*>("commandImage")||findChild<QToolButton*>("commandVideo")||
            findChild<QToolButton*>("commandAudio"))return fail(__LINE__,"single Analysis ribbon command");
        analysisCommand->click();
        const QStringList analysisRows{"Image","Evidence heatmaps","Video","Timeline analysis","Full-frame analysis","Edit detection",
            "Speed analysis","Audio","Spectral analysis","Channel analysis","Edit detection","Compare"};
        auto* analysisTitle=findChild<QLabel*>("folderTitle");
        if(folders->count()!=analysisRows.size()||!analysisTitle||analysisTitle->text()!="Analysis")
            return fail(__LINE__,"grouped Analysis navigation");
        for(int row=0;row<analysisRows.size();++row){
            if(folders->item(row)->text()!=analysisRows[row])return fail(__LINE__,"Analysis function order");
            const bool heading=row==0||row==2||row==7;
            if(folders->item(row)->flags().testFlag(Qt::ItemIsSelectable)==heading)
                return fail(__LINE__,"Analysis header selection policy");
            if(heading)continue;
            const int medium=row==11?CompareService:row==1?ImageService:row<=6?VideoService:AudioService;
            const int op=row==11||row==1?0:row<=6?row-3:row-8;
            folders->setCurrentRow(row);
            if(pages->currentIndex()!=first_service_page_+medium||folders->currentRow()!=row||
                services_[medium].operation->currentIndex()!=op||!services_[medium].operation->isHidden())
                return fail(__LINE__,"direct Analysis function routing");
        }
        findChild<QToolButton*>("commandHome")->click();analysisCommand->click();
        if(pages->currentIndex()!=first_service_page_+CompareService||folders->currentRow()!=11)
            return fail(__LINE__,"Analysis remembers selected function");
        folders->setCurrentRow(1);
        if(services_[ImageService].operation->count()!=1||findChild<QPushButton*>("imagePrecision")||
            findChild<QPushButton*>("audioQuality")||findChild<QPushButton*>("advancedImage"))
            return fail(__LINE__,"Analysis excludes duplicate or generic Image entries");
        // Real navigation must not leave a fading graphics effect on the
        // destination page or expose a preceding image evidence surface.
        {
            auto& imageService=services_[ImageService];
            auto* marker=new QLabel("Image paint isolation");
            marker->setStyleSheet("background:#ff00ff;color:#ff00ff;");
            imageService.results->addTab(marker,"Paint isolation");
            imageService.results->setCurrentWidget(marker);
            QCoreApplication::processEvents();
            for(int row:{3,8,1,3,1,8}){
                folders->setCurrentRow(row);QCoreApplication::processEvents();
                if(pages->currentWidget()->graphicsEffect()||
                    !pages->currentWidget()->autoFillBackground()||
                    marker->isVisible()!=(row==1))
                    return fail(__LINE__,"opaque Analysis page isolation");
                const auto frame=pages->currentWidget()->grab().toImage().convertToFormat(QImage::Format_RGB32);
                if(frame.isNull())return fail(__LINE__,"Analysis page paint");
                if(row!=1){
                    int residue=0;
                    for(int y=0;y<frame.height();y+=4)for(int x=0;x<frame.width();x+=4)
                        if(frame.pixelColor(x,y)==QColor("#ff00ff"))++residue;
                    if(residue>0)return fail(__LINE__,"previous image leaked into Analysis page");
                }
            }
            imageService.results->removeTab(imageService.results->indexOf(marker));delete marker;
        }
        findChild<QToolButton*>("commandSettings")->click();
        if(pages->currentIndex()!=5)return fail(__LINE__, "settings navigation");
        pages->setCurrentIndex(0);
        if(pages->widget(0)->findChild<QPushButton*>("startDashboardReview")||
            pages->widget(1)->findChild<QPushButton*>("scanLibrary")||
            !pages->widget(0)->findChild<QPushButton*>("openDashboardReview")||!dashboard_chart_)return fail(__LINE__, "review-only dashboard controls");
        pages->widget(0)->findChild<QPushButton*>("openSettings")->click();
        if(pages->currentIndex()!=5)return fail(__LINE__, "dashboard settings navigation");
        const auto* sidebar_title=findChild<QLabel*>("folderTitle");
        if(!sidebar_title||sidebar_title->text()!="Settings"||folders->count()!=6)return fail(__LINE__,"settings sidebar");
        const QStringList settings_ids{"settingsPrivacyPage","settingsLocationsPage","settingsModelsPage","settingsRuntimePage","settingsHistoryPage","settingsDiagnosticsPage"};
        for(int row=0;row<folders->count();++row){
            folders->setCurrentRow(row);
            auto* section=setting_sections->currentWidget();
            if(setting_sections->currentIndex()!=row||section->objectName()!=settings_ids[row]||
                !section->findChild<QLabel*>("settingsPageHeading")||section->findChild<QFrame*>("surface"))
                return fail(__LINE__,"settings page identity",settings_ids[row]);
            const auto scrollAreas=section->findChildren<QScrollArea*>();
            if(row!=2&&!scrollAreas.isEmpty())return fail(__LINE__,"fixed Settings page has a scroll area",settings_ids[row]);
            if(row==2){
                auto* advancedArea=section->findChild<QScrollArea*>("settingsAdvancedSimilarityOptions");
                auto* advancedToggle=section->findChild<QToolButton*>("settingsAdvancedRetrieval");
                if(scrollAreas.size()!=1||!advancedArea||scrollAreas.first()!=advancedArea||!advancedToggle||
                    !advancedToggle->isCheckable()||advancedToggle->isChecked()||!advancedArea->isHidden()||
                    advancedArea->maximumHeight()!=210||advancedArea->horizontalScrollBarPolicy()!=Qt::ScrollBarAlwaysOff||
                    !advancedArea->widget()||!advancedArea->widgetResizable()||
                    !advancedArea->findChild<QComboBox*>("settingsAdvancedSearchStrategy")||
                    !advancedArea->findChild<QCheckBox*>("settingsSecondaryEnabled")||
                    !advancedArea->findChild<QCheckBox*>("settingsPrecisionEnabled")||
                    advancedArea->isAncestorOf(section->findChild<QComboBox*>("settingsSemanticDevice")))
                    return fail(__LINE__,"fixed Model inference page and collapsed bounded expert panel");
                QCoreApplication::processEvents();
                const QSize beforeExpansion=size();
                advancedToggle->click();QCoreApplication::processEvents();
                const QRect expertBounds(advancedArea->mapTo(section,QPoint(0,0)),advancedArea->size());
                if(!advancedToggle->isChecked()||advancedToggle->arrowType()!=Qt::DownArrow||
                    advancedArea->isHidden()||advancedArea->height()<56||advancedArea->height()>210||
                    !section->rect().contains(expertBounds)||size()!=beforeExpansion)
                    return fail(__LINE__,"expert panel expands without scrolling or resizing the Settings page",
                        QString("panel=%1x%2 page=%3x%4 window=%5x%6").arg(advancedArea->width()).arg(advancedArea->height())
                            .arg(section->width()).arg(section->height()).arg(width()).arg(height()));
                advancedToggle->click();QCoreApplication::processEvents();
                if(advancedToggle->isChecked()||advancedToggle->arrowType()!=Qt::RightArrow||!advancedArea->isHidden())
                    return fail(__LINE__,"expert panel collapses");
            }
        }
        const auto* modelPage=setting_sections->widget(2);
        const auto* semanticDevice=modelPage->findChild<QComboBox*>("settingsSemanticDevice");
        if(!semanticDevice||semanticDevice->count()!=3||semanticDevice->itemText(0)!="Automatic (CUDA preferred)"||
            semanticDevice->itemText(1)!="CPU"||semanticDevice->itemText(2)!="CUDA"||
            !modelPage->findChild<QLabel*>("settingsSemanticModel")||!modelPage->findChild<QLabel*>("settingsSemanticStatus"))
            return fail(__LINE__,"integrated CUDA-first semantic model settings");
        const auto expectedDevice=semanticDevice->currentIndex()==1?QString("cpu"):semanticDevice->currentIndex()==2?QString("cuda"):QString("auto");
        if(semantic_device()!=expectedDevice)return fail(__LINE__,"semantic device preference matches runtime policy");
        const auto* location_page=setting_sections->widget(1);
        if(!location_page->isAncestorOf(library_)||!location_page->isAncestorOf(workspace_)||
            !location_page->isAncestorOf(quarantine_)||!location_page->findChild<QPushButton*>("initializeWorkspace")||
            !location_page->findChild<QPushButton*>("initializeQuarantine"))return fail(__LINE__,"consolidated storage paths and native controls");
        pages->setCurrentIndex(2);
        if(sidebar_title->text()!="Image"||folders->count()!=1||folders->item(0)->text()!="Evidence heatmaps")return fail(__LINE__,"image sidebar");
        pages->setCurrentIndex(0);
        if(sidebar_title->text()!="Review overview"||folders->count()!=3)return fail(__LINE__,"library sidebar");
        folders->setCurrentRow(1);
        if(pages->currentIndex()!=0||overview_filter_->currentIndex()!=1)return fail(__LINE__,"exact sidebar filter");
        overview_filter_->setCurrentIndex(2);
        if(folders->currentRow()!=2)return fail(__LINE__,"reverse sidebar filter synchronization");
        folders->setCurrentRow(0);
        if(overview_filter_->currentIndex()!=0)return fail(__LINE__,"reset sidebar filter");
        for(int index=1;index<=4;++index){
            pages->setCurrentIndex(0);
            pages->setCurrentIndex(index);
            if(pages->currentIndex()!=index)return fail(__LINE__, "page switch");
        }
        pages->setCurrentIndex(1);
        QTemporaryDir temp;
        if(!temp.isValid()||!QSqlDatabase::isDriverAvailable("QSQLITE"))return fail(__LINE__, "temporary database and SQLite");
        if(!QDir(temp.path()).mkdir("nested")||!LibraryView::within_root(temp.path(),temp.filePath("nested"))||
            LibraryView::within_root(temp.path(),QDir(temp.path()).absoluteFilePath("..")))return fail(__LINE__,"library root containment");
        for(const auto* filename:{"sample.png","sample.mp4","sample.wav","notes.txt"}){
            QFile media_fixture(temp.filePath(QString::fromLatin1(filename)));
            if(!media_fixture.open(QIODevice::WriteOnly))return fail(__LINE__,"library filesystem fixture");
        }
        QImage real_preview(32,24,QImage::Format_RGB888);
        real_preview.fill(QColor(211,43,37));
        if(!real_preview.save(temp.filePath("sample.png"),"PNG"))return fail(__LINE__,"real PNG fixture");
        library_view_->set_library(temp.path());
        auto* browser=library_view_->findChild<QTreeView*>("libraryFiles");
        auto* file_types=library_view_->findChild<QComboBox*>("libraryFileTypes");
        if(!browser||!file_types||!browser->model())return fail(__LINE__,"library browser controls");
        if(file_types->count()!=static_cast<int>(media::media_formats.size())+1)
            return fail(__LINE__,"canonical format selector count");
        for(const auto& entry:media::media_formats){
            const auto suffix=QString::fromUtf8(reinterpret_cast<const char*>(entry.extension.data()),static_cast<qsizetype>(entry.extension.size()));
            const auto mode=entry.family==media::FormatFamily::image?LibraryView::Mode::Images:
                entry.family==media::FormatFamily::video?LibraryView::Mode::Videos:LibraryView::Mode::Audio;
            if(!LibraryView::patterns(mode).contains("*"+suffix)||file_types->findData("*"+suffix)<0)
                return fail(__LINE__,"canonical format selector membership",suffix);
        }
        const auto visible_names=[browser]{
            QStringList names;
            const auto root=browser->rootIndex();
            for(int row=0;row<browser->model()->rowCount(root);++row)
                names.push_back(browser->model()->index(row,0,root).data().toString());
            names.sort();
            return names;
        };
        const auto expect_names=[&](QStringList expected){
            expected.sort();
            QElapsedTimer deadline;
            deadline.start();
            while(visible_names()!=expected&&deadline.elapsed()<5000){
                QEventLoop loop;
                QTimer::singleShot(25,&loop,&QEventLoop::quit);
                loop.exec();
            }
            return visible_names()==expected;
        };
        // Exercise every registered extension in the actual presentation model,
        // not just the registry lookup. Synthetic contents test discovery only.
        {
            QTemporaryDir filterFixture;
            if(!filterFixture.isValid())return fail(__LINE__,"media filter fixture directory");
            const auto write=[&](const QString& name){QFile file(filterFixture.filePath(name));return file.open(QIODevice::WriteOnly);};
            QStringList allNames,imageNames,videoNames,audioNames;
            for(const auto& format:media::media_formats){
                const auto suffix=QString::fromUtf8(reinterpret_cast<const char*>(format.extension.data()),static_cast<qsizetype>(format.extension.size()));
                auto& group=format.family==media::FormatFamily::image?imageNames:format.family==media::FormatFamily::video?videoNames:audioNames;
                for(const auto& name:QStringList{"lower"+suffix,"UPPER"+suffix.toUpper()}){
                    if(!write(name))return fail(__LINE__,"media format fixture",name);
                    allNames<<name;group<<name;
                }
            }
            for(const auto& name:QStringList{"notes.txt","report.pdf","archive.zip","photo.jpg.exe","video.mp4.txt","no-extension","image.png.bak","source.cpp"}){
                if(!write(name)||LibraryView::matches_media(name,LibraryView::Mode::All))return fail(__LINE__,"non-media fixture",name);
                allNames<<name;
            }
            if(!QDir(filterFixture.path()).mkdir("folder.jpg")||!QDir(filterFixture.path()).mkdir("nested")||!write("nested/hidden.png")||
                !write(QString::fromUtf8("\xe7\x85\xa7\xe7\x89\x87.JpEg")))return fail(__LINE__,"folder and Unicode media fixtures");
            allNames<<QString::fromUtf8("\xe7\x85\xa7\xe7\x89\x87.JpEg");imageNames<<QString::fromUtf8("\xe7\x85\xa7\xe7\x89\x87.JpEg");
            const QStringList visibleFolders{"folder.jpg","nested"};allNames+=visibleFolders;imageNames+=visibleFolders;videoNames+=visibleFolders;audioNames+=visibleFolders;
            library_view_->set_library(filterFixture.path());
            for(const auto& entry:std::array<std::pair<LibraryView::Mode,QStringList>,4>{{
                {LibraryView::Mode::All,allNames},{LibraryView::Mode::Images,imageNames},
                {LibraryView::Mode::Videos,videoNames},{LibraryView::Mode::Audio,audioNames}}}){
                library_view_->select_mode(entry.first);
                if(!expect_names(entry.second))return fail(__LINE__,"actual media registry filtering",visible_names().join(", "));
                const auto* grid=library_view_->findChild<QListView*>("libraryItems");
                if(!grid||grid->model()!=browser->model()||grid->rootIndex()!=browser->rootIndex())return fail(__LINE__,"shared media filter in both arrangements");
            }
            library_view_->select_mode(LibraryView::Mode::FileTypes);file_types->setCurrentIndex(file_types->findText("PNG"));
            if(!expect_names({"folder.jpg","nested","lower.png","UPPER.PNG"}))return fail(__LINE__,"exact case-insensitive extension filtering");
            library_view_->set_library(temp.path());
        }
        library_view_->select_mode(LibraryView::Mode::All);
        if(!expect_names({"nested","notes.txt","sample.png","sample.mp4","sample.wav"}))return fail(__LINE__,"all media listing");
        library_view_->select_mode(LibraryView::Mode::Images);
        if(!expect_names({"nested","sample.png"}))return fail(__LINE__,"image listing");
        library_view_->select_mode(LibraryView::Mode::Videos);
        if(!expect_names({"nested","sample.mp4"}))return fail(__LINE__,"video listing");
        library_view_->select_mode(LibraryView::Mode::Audio);
        if(!expect_names({"nested","sample.wav"}))return fail(__LINE__,"audio listing");
        const auto* compact_audio=library_view_->findChild<QListView*>("libraryItems");
        if(!compact_audio||compact_audio->iconSize().width()>82||
            compact_audio->gridSize().height()!=compact_audio->iconSize().height()+52)
            return fail(__LINE__,"compact square audio grid");
        library_view_->select_mode(LibraryView::Mode::Folders);
        if(!expect_names({"nested"}))return fail(__LINE__,"folder listing");
        library_view_->select_mode(LibraryView::Mode::FileTypes);
        file_types->setCurrentIndex(file_types->findText("PNG"));
        if(!expect_names({"nested","sample.png"}))return fail(__LINE__,"extension listing");
        library_view_->select_mode(LibraryView::Mode::All);
        if(!expect_names({"nested","notes.txt","sample.png","sample.mp4","sample.wav"}))return fail(__LINE__,"restore all files");
        auto* details=library_view_->findChild<QFrame*>("libraryDetails");
        auto* arrangement=findChild<QToolButton*>("libraryArrangement");
        auto* sort_control=findChild<QToolButton*>("librarySort");
        auto* listing=library_view_->findChild<QStackedWidget*>("libraryArrangements");
        auto* current_path=findChild<QLabel*>("libraryCurrentPath");
        if(!details||!details->isHidden()||!arrangement||arrangement->menu()||!sort_control||!sort_control->menu()||!listing||listing->currentIndex()!=1||!current_path||
            current_path->text()!=QDir::toNativeSeparators(QFileInfo(temp.path()).canonicalFilePath()))return fail(__LINE__,"library footer and hidden details");
        if(!dynamic_cast<RibbonButton*>(arrangement)||!dynamic_cast<RibbonButton*>(sort_control))
            return fail(__LINE__,"compact library control components");
        const auto* toolbar=findChild<QWidget*>("libraryToolbar");
        if(!toolbar)return fail(__LINE__,"compact library toolbar");
        const QSize expectedCompactSize(90,21);
        for(const auto* control:{arrangement,sort_control}){
            if(control->size()!=expectedCompactSize||control->minimumSize()!=expectedCompactSize||
                control->maximumSize()!=expectedCompactSize||control->iconSize()!=QSize(12,12))
                return fail(__LINE__,"compact library control dimensions",
                    QString("%1 actual=%2x%3 expected=90x21 icon=%4x%5").arg(control->text())
                        .arg(control->width()).arg(control->height()).arg(control->iconSize().width()).arg(control->iconSize().height()));
        }
        const QRect sortBounds(sort_control->mapTo(toolbar,QPoint(0,0)),sort_control->size());
        const QRect viewBounds(arrangement->mapTo(toolbar,QPoint(0,0)),arrangement->size());
        const QRect pathBounds(current_path->mapTo(toolbar,QPoint(0,0)),current_path->size());
        if(!toolbar->rect().contains(sortBounds)||!toolbar->rect().contains(viewBounds)||
            sortBounds.right()!=viewBounds.right()||viewBounds.right()!=toolbar->rect().right()||
            sortBounds.bottom()>=viewBounds.top()||pathBounds.bottom()>=sortBounds.top())
            return fail(__LINE__,"compact library right-aligned vertical controls below original path row",
                QString("toolbar=%1x%2 sort=%3,%4 view=%5,%6 path bottom=%7").arg(toolbar->width()).arg(toolbar->height())
                    .arg(sortBounds.x()).arg(sortBounds.y()).arg(viewBounds.x()).arg(viewBounds.y()).arg(pathBounds.bottom()));
        if(sort_control->menu()->actions().size()!=7||arrangement->toolTip()!="Switch to Details")
            return fail(__LINE__,"compact library control functionality");
        sort_control->menu()->actions().at(2)->trigger();
        if(!sort_control->menu()->actions().at(2)->isChecked())return fail(__LINE__,"library sort field");
        sort_control->menu()->actions().at(0)->trigger();
        sort_control->menu()->actions().at(6)->trigger();
        const auto descending_names=[browser]{
            QStringList names;
            for(int row=0;row<browser->model()->rowCount(browser->rootIndex());++row){
                const auto name=browser->model()->index(row,0,browser->rootIndex()).data().toString();
                if(name.startsWith("sample."))names.push_back(name);
            }
            return names==QStringList{"sample.wav","sample.png","sample.mp4"};
        };
        QElapsedTimer sort_deadline;sort_deadline.start();
        while(!descending_names()&&sort_deadline.elapsed()<5000){
            QEventLoop loop;QTimer::singleShot(25,&loop,&QEventLoop::quit);loop.exec();
        }
        if(!descending_names())return fail(__LINE__,"library descending sort");
        sort_control->menu()->actions().at(5)->trigger();
        library_view_->select_file(temp.filePath("sample.png"));
        if(details->isHidden()||library_view_->findChild<QLabel*>("libraryDetailName")->text()!="sample.png")return fail(__LINE__,"selected file details");
        arrangement->click();
        if(listing->currentIndex()!=0||details->isHidden()||arrangement->toolTip()!="Switch to thumbnails")return fail(__LINE__,"direct details toggle");
        arrangement->click();
        if(listing->currentIndex()!=1||details->isHidden())return fail(__LINE__,"direct thumbnail toggle");
        auto* items=library_view_->findChild<QListView*>("libraryItems");
        if(!items||items->selectionModel()!=browser->selectionModel())return fail(__LINE__,"shared library selection");
        QModelIndex audio_entry;
        for(int row=0;row<browser->model()->rowCount(browser->rootIndex());++row){
            const auto candidate_entry=browser->model()->index(row,0,browser->rootIndex());
            if(candidate_entry.data().toString()=="sample.wav")audio_entry=candidate_entry;
        }
        if(!audio_entry.isValid())return fail(__LINE__,"audio listing index");
        const auto cover=LibraryThumbnails::audio_cover(QFileInfo(temp.filePath("sample.wav")));
        if(cover.isNull()||!LibraryThumbnails::audio_cover(QFileInfo(temp.filePath("sample.png"))).isNull())
            return fail(__LINE__,"audio-only cover");
        {
            QTemporaryDir cover_fixtures;
            if(!cover_fixtures.isValid())return fail(__LINE__,"audio cover fixture");
            QSet<qint64> distinct_colors;
            for(const auto& pattern:LibraryView::patterns(LibraryView::Mode::Audio)){
                const auto filename=cover_fixtures.filePath("audio"+pattern.mid(1).toUpper());
                QFile file(filename);
                if(!file.open(QIODevice::WriteOnly))return fail(__LINE__,"audio cover fixture creation");
                file.close();
                const auto icon=LibraryThumbnails::audio_cover(QFileInfo(filename));
                if(icon.isNull()||icon.cacheKey()!=LibraryThumbnails::audio_cover(QFileInfo(filename)).cacheKey())
                    return fail(__LINE__,"canonical audio cover coverage and stable color");
                distinct_colors.insert(icon.cacheKey());
            }
            for(int i=0;i<64;++i){
                const auto filename=cover_fixtures.filePath(QString("track-%1.mp3").arg(i));
                QFile file(filename);
                if(!file.open(QIODevice::WriteOnly))return fail(__LINE__,"audio palette fixture");
                file.close();
                const auto icon=LibraryThumbnails::audio_cover(QFileInfo(filename));
                if(icon.isNull()||icon.cacheKey()!=LibraryThumbnails::audio_cover(QFileInfo(filename)).cacheKey())
                    return fail(__LINE__,"stable per-file audio palette");
                distinct_colors.insert(icon.cacheKey());
            }
            if(distinct_colors.size()<6||distinct_colors.size()>12)
                return fail(__LINE__,"audio palette diversity");
        }
        items->selectionModel()->setCurrentIndex(audio_entry,QItemSelectionModel::ClearAndSelect);
        if(details->isHidden()||library_view_->findChild<QLabel*>("libraryDetailName")->text()!="sample.wav")return fail(__LINE__,"icon view selection details");
        const auto* audio_preview=details->findChild<QLabel*>("libraryPreview");
        if(!audio_preview||audio_preview->pixmap().toImage()!=cover.pixmap(88,88).toImage())
            return fail(__LINE__,"audio details uses shared speaker cover");
        arrangement->click();
        if(listing->currentIndex()!=0||items->viewMode()!=QListView::IconMode||browser->iconSize()!=QSize(32,32)||
            !dynamic_cast<LibraryDetailsRows*>(browser->itemDelegate()))return fail(__LINE__,"details arrangement and thumbnail delegate");
        const auto sample=QByteArray("{\"width\":1,\"height\":1,\"rgb_hex\":\"ff0000\",\"source_sha256\":\"")+QByteArray(64,'a')+"\"}";
        const auto decoded=LibraryThumbnails::parse_preview(sample);
        if(decoded.size()!=QSize(1,1)||decoded.pixelColor(0,0)!=QColor(255,0,0)||!LibraryThumbnails::parse_preview("{\"width\":193}").isNull())return fail(__LINE__,"bounded thumbnail evidence");
        browser->selectionModel()->clearSelection();
        if(!details->isHidden())return fail(__LINE__,"clear selection hides details");
        pages->setCurrentIndex(6);
        arrangement->click();
        // Use real supported images so the geometry oracle exercises thumbnails.
        for(int row=0;row<12;++row){
            const auto tilePath=temp.filePath(QString("tile-%1.png").arg(row,2,10,QChar('0')));
            if(!QFile::copy(temp.filePath("sample.png"),tilePath))return fail(__LINE__,"grid geometry PNG fixture",tilePath);
        }
        QStringList gridNames{"nested","notes.txt","sample.png","sample.mp4","sample.wav"};
        for(int row=0;row<12;++row)gridNames<<QString("tile-%1.png").arg(row,2,10,QChar('0'));
        if(!expect_names(gridNames))return fail(__LINE__,"grid fixtures visible under All media",visible_names().join(", "));
        const auto wait_grid=[items](int columns){
            QElapsedTimer timer;timer.start();
            do{
                QEventLoop loop;QTimer::singleShot(25,&loop,&QEventLoop::quit);loop.exec();
                const auto root=items->rootIndex();
                const int available=qMin(items->viewport()->width(),items->maximumViewportSize().width());
                if(items->model()->rowCount(root)<=columns||items->gridSize().width()!=qMax(1,(available-12)/columns))continue;
                const auto first=items->visualRect(items->model()->index(0,0,root));
                const auto last=items->visualRect(items->model()->index(columns-1,0,root));
                const auto next=items->visualRect(items->model()->index(columns,0,root));
                if(first.isValid()&&last.isValid()&&next.isValid()&&last.top()==first.top()&&last.left()>first.left()&&next.top()>first.top())return true;
            }while(timer.elapsed()<2000);
            return false;
        };
        // Exercise a directory larger than two of the former 128-item
        // layout batches. Repainting and idle thumbnail work must not move
        // the scrollbar or change its range after discovery has settled.
        {
            QTemporaryDir scrollFixture;
            if(!scrollFixture.isValid())return fail(__LINE__,"scroll stability fixture");
            for(int i=0;i<300;++i){
                QFile file(scrollFixture.filePath(QString("entry-%1.txt").arg(i,4,10,QChar('0'))));
                if(!file.open(QIODevice::WriteOnly))return fail(__LINE__,"scroll stability file fixture");
            }
            LibraryView isolated;
            isolated.resize(960,480);isolated.show();isolated.set_library(scrollFixture.path());
            auto* grid=isolated.findChild<QListView*>("libraryItems");
            if(!grid||grid->layoutMode()!=QListView::SinglePass||grid->verticalScrollMode()!=QAbstractItemView::ScrollPerPixel||
                grid->verticalScrollBarPolicy()!=Qt::ScrollBarAlwaysOn)return fail(__LINE__,"stable pixel scrolling configuration");
            auto* scroll=grid->verticalScrollBar();
            QElapsedTimer deadline;deadline.start();
            while((grid->model()->rowCount(grid->rootIndex())!=300||scroll->maximum()==0)&&deadline.elapsed()<5000){
                QEventLoop loop;QTimer::singleShot(25,&loop,&QEventLoop::quit);loop.exec();
            }
            if(grid->model()->rowCount(grid->rootIndex())!=300||scroll->maximum()==0)return fail(__LINE__,"scroll fixture layout complete");
            {QEventLoop loop;QTimer::singleShot(200,&loop,&QEventLoop::quit);loop.exec();}
            scroll->setValue(scroll->maximum()/2);QCoreApplication::processEvents();
            const auto range=scroll->maximum(),position=scroll->value(),step=scroll->pageStep();
            const auto geometry=grid->gridSize();int rangeChanges=0,valueChanges=0;
            QObject::connect(scroll,&QScrollBar::rangeChanged,&isolated,[&](int,int){++rangeChanges;});
            QObject::connect(scroll,&QScrollBar::valueChanged,&isolated,[&](int){++valueChanges;});
            for(int i=0;i<5;++i){
                grid->viewport()->update();QEventLoop loop;QTimer::singleShot(40,&loop,&QEventLoop::quit);loop.exec();
            }
            if(rangeChanges||valueChanges||scroll->maximum()!=range||scroll->value()!=position||scroll->pageStep()!=step||grid->gridSize()!=geometry)
                return fail(__LINE__,"idle grid repaint preserves scrollbar geometry");
            QObject::disconnect(scroll,nullptr,&isolated,nullptr);
            isolated.hide();
        }
        if(!wait_grid(8))return fail(__LINE__,"eight columns without details",QString("rows=%1 viewport=%2 grid=%3 detailsHidden=%4").arg(items->model()->rowCount(items->rootIndex())).arg(items->viewport()->width()).arg(items->gridSize().width()).arg(details->isHidden()));
        library_view_->select_file(temp.filePath("sample.png"));
        if(!wait_grid(6))return fail(__LINE__,"six columns with details");
        auto* folder_panel=findChild<QWidget*>("folderPane");
        auto* arrangements=library_view_->findChild<QStackedWidget*>("libraryArrangements");
        if(!folder_panel||!arrangements)return fail(__LINE__,"workspace panels");
        const auto top=[this](QWidget* widget){return widget->mapTo(this,QPoint()).y();};
        const auto bottom=[&top](QWidget* widget){return top(widget)+widget->height();};
        if(qAbs(top(folder_panel)-top(arrangements))>1||qAbs(top(details)-top(arrangements))>1||
            qAbs(bottom(folder_panel)-bottom(arrangements))>1||qAbs(bottom(details)-bottom(arrangements))>1)return fail(__LINE__,"aligned library panel edges");
        auto* detail_component=dynamic_cast<LibraryDetails*>(details);
        auto* next_page=details->findChild<QPushButton*>("libraryDetailNext");
        auto* previous_page=details->findChild<QPushButton*>("libraryDetailPrevious");
        auto* page_number=details->findChild<QLabel*>("libraryDetailPageNumber");
        auto* metrics=details->findChild<QLabel*>("libraryAnalysisMetrics");
        if(!detail_component||!next_page||!previous_page||!page_number||!metrics||detail_component->page_count()!=2||
            page_number->text()!="1 / 1"||previous_page->isEnabled()||details->findChild<QScrollArea*>()||
            details->findChild<QPushButton*>("libraryFullReport")||details->findChild<QPushButton*>("libraryAnalyzeAdvanced"))return fail(__LINE__,"fixed paginated inspector");
        {
            LibraryDetails report_fixture;
            report_fixture.resize(300,520);
            report_fixture.select_file(temp.filePath("sample.png"));
            QApplication::processEvents();
            auto* report_next=report_fixture.findChild<QPushButton*>("libraryDetailNext");
            auto* report_previous=report_fixture.findChild<QPushButton*>("libraryDetailPrevious");
            auto* report_number=report_fixture.findChild<QLabel*>("libraryDetailPageNumber");
            auto* report_metrics=report_fixture.findChild<QLabel*>("libraryAnalysisMetrics");
            auto* scope=report_fixture.findChild<QLabel*>("libraryAnalysisScope");
            if(!report_next||!report_previous||!report_number||!report_metrics||!scope)return fail(__LINE__,"report fixture controls");
            auto* file_tab=report_fixture.findChild<QPushButton*>("libraryDetailCategory0");
            auto* quality_tab=report_fixture.findChild<QPushButton*>("libraryDetailCategory1");
            auto* frames_tab=report_fixture.findChild<QPushButton*>("libraryDetailCategory2");
            if(!file_tab||!quality_tab||!frames_tab||!file_tab->isChecked()||frames_tab->isVisible())return fail(__LINE__,"image inspector categories");
            quality_tab->click();
            if(!quality_tab->isChecked()||report_number->text()!="1 / 1")return fail(__LINE__,"direct quality category");
            QJsonObject quality{{"mean_luma",.45},{"luma_stddev",.15},{"clipped_fraction",.01},
                {"laplacian_energy",.02},{"edge_energy",.03},{"flat_noise_proxy",.04},{"block_ratio_proxy",1.2},
                {"perceptual",QJsonObject{{"blur_reblur",.25},{"haar_noise_mad",.01},{"weak_grid",.1},{"ringing_proxy",.05}}},
                {"internal_flag",true}};
            for(int i=0;i<40;++i)quality.insert(QString("metric_%1").arg(i,2,10,QChar('0')),i);
            report_fixture.show_analysis(temp.filePath("sample.png"),"image",QJsonObject{{"review_only",true},{"width",32},{"height",24},{"quality",quality},{"frames",QJsonArray{QJsonObject{{"width",32},{"height",24},{"white_background",quality}}}},{"nested",QJsonArray{true,false,QJsonObject{{"last_field","complete"}}}}});
            QApplication::processEvents();
            if(!scope->isHidden()||report_metrics->isHidden())return fail(__LINE__,"completed report status");
            QStringList forward;
            int turns=0;
            for(;;){
                forward<<report_metrics->text();
                if(!report_next->isEnabled())break;
                if(++turns>100)return fail(__LINE__,"report pagination termination");
                report_next->click();
            }
            if(turns==0||!quality_tab->isChecked()||!report_number->text().contains(QString("/ %1").arg(turns+1))||report_number->text().contains('|'))return fail(__LINE__,"single-level report pagination");
            const auto compact=[](QString text){
                text.remove(QRegularExpression("\\s+"));return text;
            };
            QStringList rendered;
            for(const auto& html:forward){
                QTextDocument document;document.setDefaultFont(report_metrics->font());document.setDocumentMargin(0);
                document.setHtml(html);document.setTextWidth(report_metrics->contentsRect().width());
                if(document.size().height()>report_metrics->contentsRect().height()+1)return fail(__LINE__,"report table fits fixed page");
                rendered<<document.toPlainText();
            }
            const auto all=compact(rendered.join('\n'));
            for(const auto& expected:QStringList{"Resolution32x24px","Exposureandcontrast","Meanluminance0.45",
                "Detailandartifacts","Blurestimate0.25","Clippedpixels1%","Firstframe/page"})
                if(!all.contains(expected))return fail(__LINE__,"curated grouped report",all);
            for(const auto& unwanted:QStringList{"Metric","Internalflag","Component1","Lastfield","Reviewonly","Yes","No:"})
                if(all.contains(unwanted))return fail(__LINE__,"unlisted evidence leaked into inspector",all);
            const auto raw=QJsonDocument::fromJson(report_fixture.raw_report().toUtf8()).object();
            if(raw.value("quality").toObject()!=quality||!raw.value("review_only").toBool()||
                raw.value("nested").toArray().size()!=3)
                return fail(__LINE__,"complete original JSON retained");
            for(qsizetype i=forward.size()-2;i>=0;--i){
                if(!report_previous->isEnabled())return fail(__LINE__,"reverse report pagination");
                report_previous->click();
                if(report_metrics->text()!=forward.at(i))return fail(__LINE__,"reverse report page contents");
            }
            if(report_previous->isEnabled()||!quality_tab->isChecked())return fail(__LINE__,"pagination cannot cross categories");
            report_fixture.show_analysis(temp.filePath("sample.png"),"image",QJsonObject{{"review_only",true},{"mean_luma",0.0965945521600657}});
            QApplication::processEvents();
            QString numeric_text;
            for(int page=0;;++page){
                QTextDocument compact_value;
                compact_value.setDefaultFont(report_metrics->font());
                compact_value.setDocumentMargin(0);
                compact_value.setHtml(report_metrics->text());
                compact_value.setTextWidth(report_metrics->contentsRect().width());
                numeric_text+=compact_value.toPlainText();
                if(!report_next->isEnabled())break;
                if(page>=10)return fail(__LINE__,"numeric report pagination termination",numeric_text);
                report_next->click();
            }
            const auto normalized=compact(numeric_text);
            if(normalized!="ExposureandcontrastMeanluminance0.0965946")
                return fail(__LINE__,"compact floating point display",normalized);
            const auto exact=report_fixture.exact_report();
            if(compact(exact)!="Meanluma:0.0965945521600657Reviewonly:true")
                return fail(__LINE__,"exact floating point preservation",exact);
            report_fixture.show_analysis(temp.filePath("sample.png"),"image",QJsonObject{{"review_only",true},{"natural_statistics",QJsonArray{0.11,0.22,0.33,0.44,0.55,0.66}}});
            QApplication::processEvents();
            QString labels;
            for(int page=0;;++page){
                QTextDocument doc;doc.setHtml(report_metrics->text());labels+=doc.toPlainText();
                if(!report_next->isEnabled())break;
                if(page>=20)return fail(__LINE__,"named statistics pagination");
                report_next->click();
            }
            const auto normalized_labels=compact(labels);
            if(normalized_labels.contains("Variance")||normalized_labels.contains("Kurtosis")||
                QJsonDocument::fromJson(report_fixture.raw_report().toUtf8()).object().value("natural_statistics").toArray().size()!=6)
                return fail(__LINE__,"technical statistics only in complete evidence",labels);
            report_fixture.show_analysis_error(temp.filePath("sample.png"),"Read file identity failed");
            if(!report_metrics->isHidden()||!scope->text().contains("Read file identity"))return fail(__LINE__,"inline analysis error");
            if(report_number->text()!="1 / 1"||report_next->isEnabled()||report_previous->isEnabled())return fail(__LINE__,"single category pagination");
            file_tab->click();
            if(report_number->text()!="1 / 1"||!file_tab->isChecked())return fail(__LINE__,"return to properties");
            report_fixture.select_file(temp.filePath("sample.png"));
            auto* precision_tab=report_fixture.findChild<QPushButton*>("libraryDetailCategory2");
            if(!precision_tab||precision_tab->isVisible())return fail(__LINE__,"precision initially hidden");
            report_fixture.show_analysis(temp.filePath("sample.png"),"precision",QJsonObject{{"review_only",true},{"sample_bits",16}});
            if(precision_tab->isVisible())return fail(__LINE__,"invalid precision remains hidden");
            QJsonObject native_report{{"review_only",true},{"complete",true},{"mutation_authorized",false},
                {"source_sha256",QString(64,'a')},{"quality_scope","single_full_image"},{"width",32},{"height",32},
                {"native_precision",QJsonObject{{"complete",false},{"pages",QJsonArray{}}}}};
            report_fixture.show_analysis(temp.filePath("sample.png"),"precision",native_report);
            if(precision_tab->isVisible())return fail(__LINE__,"Incomplete native samples must remain hidden");
            native_report["native_precision"]=QJsonObject{{"complete",true},{"pages",QJsonArray{
                QJsonObject{{"bits",16},{"channels",1},{"statistics",QJsonArray{
                    QJsonObject{{"finite",1024},{"min",65534},{"max",65535},{"mean",65534.5},{"variance",.25}}}}}}}};
            report_fixture.show_analysis(temp.filePath("sample.png"),"precision",native_report);
            if(!precision_tab->isVisible()||precision_tab->text()!="Precision")return fail(__LINE__,"valid precision category");
            precision_tab->click();
            if(!precision_tab->isChecked()||!report_fixture.exact_report().contains("65534.5"))return fail(__LINE__,"precision exact report");
            report_fixture.select_file(temp.filePath("sample.mp4"));
            auto* audio_tab=report_fixture.findChild<QPushButton*>("libraryDetailCategory3");
            if(!audio_tab||!frames_tab->isVisible()||audio_tab->isVisible()||report_fixture.page_count()!=3)return fail(__LINE__,"unverified audio hidden");
            report_fixture.show_analysis(temp.filePath("sample.mp4"),"audio",QJsonObject{{"review_only",true},{"audio",QJsonValue()}});
            if(audio_tab->isVisible())return fail(__LINE__,"invalid audio remains hidden");
            report_fixture.show_analysis(temp.filePath("sample.mp4"),"audio",QJsonObject{{"review_only",true},{"audio",QJsonObject{{"rms",0.125}}}});
            if(!audio_tab->isVisible()||report_fixture.page_count()!=4)return fail(__LINE__,"valid audio category");
            audio_tab->click();
            if(!audio_tab->isChecked()||report_number->text()!="1 / 1")return fail(__LINE__,"direct audio category");
            file_tab->click();
            if(!file_tab->isChecked()||report_number->text()!="1 / 1")return fail(__LINE__,"direct file category");
            const auto long_name=QString(170,QChar('W'))+".png";
            QFile long_file(temp.filePath(long_name));
            if(!long_file.open(QIODevice::WriteOnly))return fail(__LINE__,"long filename fixture");
            long_file.close();
            report_fixture.select_file(long_file.fileName());
            QApplication::processEvents();
            auto* displayed_name=report_fixture.findChild<QLabel*>("libraryDetailName");
            if(!displayed_name||displayed_name->toolTip()!=long_name||displayed_name->text().count('\n')>1||
                !displayed_name->text().contains(QChar(0x2026)))return fail(__LINE__,"two-line filename elision");
            report_fixture.clear();
        }
        {
            LibraryDetails automatic;
            QStringList requested;
            automatic.set_analysis_command([&requested](const QString&,const QString& kind){
                requested<<kind;return QStringList();
            });
            automatic.select_file(temp.filePath("sample.mp4"));
            QElapsedTimer schedule_timer;schedule_timer.start();
            while(requested.size()<3&&schedule_timer.elapsed()<1600){
                QEventLoop loop;QTimer::singleShot(25,&loop,&QEventLoop::quit);loop.exec();
            }
            if(requested!=QStringList{"video","video-dense","audio"}||automatic.page_count()!=3)return fail(__LINE__,"automatic video analysis scheduling");
            automatic.clear();requested.clear();
            automatic.select_file(temp.filePath("sample.png"));
            schedule_timer.restart();
            while(requested.isEmpty()&&schedule_timer.elapsed()<1600){
                QEventLoop loop;QTimer::singleShot(25,&loop,&QEventLoop::quit);loop.exec();
            }
            if(requested!=QStringList{"image"})return fail(__LINE__,"one image observation for all precision and color tabs");
            automatic.clear();requested.clear();
            automatic.select_file(temp.filePath("sample.png"));
            automatic.select_file(temp.filePath("sample.wav"));
            schedule_timer.restart();
            while(requested.isEmpty()&&schedule_timer.elapsed()<1600){
                QEventLoop loop;QTimer::singleShot(25,&loop,&QEventLoop::quit);loop.exec();
            }
            if(requested!=QStringList{"audio"}||automatic.page_count()!=2)return fail(__LINE__,"latest selection analysis dispatch");
            automatic.clear();
        }
#ifdef MEDIA_DESKTOP_NATIVE_PREVIEW
        auto* preview=details->findChild<QLabel*>("libraryPreview");
        auto* thumbnail_delegate=dynamic_cast<LibraryThumbnails*>(items->itemDelegate());
        if(!preview||!thumbnail_delegate)return fail(__LINE__,"native preview controls");
        const auto real_preview_loaded=[&]{
            const auto picture=preview->pixmap().toImage();
            if(picture.isNull())return false;
            const auto pixel=picture.pixelColor(picture.width()/2,picture.height()/2);
            return qAbs(pixel.red()-211)<=12&&qAbs(pixel.green()-43)<=12&&qAbs(pixel.blue()-37)<=12&&
                thumbnail_delegate->has_thumbnail(temp.filePath("sample.png"));
        };
        QElapsedTimer preview_deadline;preview_deadline.start();
        while(!real_preview_loaded()&&preview_deadline.elapsed()<22000){
            items->viewport()->update();
            QEventLoop loop;QTimer::singleShot(40,&loop,&QEventLoop::quit);loop.exec();
        }
        if(!real_preview_loaded())return fail(__LINE__,"native PNG grid thumbnail and details preview");
        arrangement->click();
        const auto selected_index=browser->selectionModel()->currentIndex().siblingAtColumn(0);
        const auto row_preview=thumbnail_delegate->visible_thumbnail(selected_index);
        if(listing->currentIndex()!=0||row_preview.isNull()||row_preview.toImage().pixelColor(row_preview.width()/2,row_preview.height()/2).red()<190)return fail(__LINE__,"details row reuses real thumbnail");
        arrangement->click();
        if(listing->currentIndex()!=1||!wait_grid(6))return fail(__LINE__,"thumbnail view restores grid");
        QProcess analysis_probe;
        analysis_probe.start(QCoreApplication::applicationFilePath(),{"--library-analysis",temp.filePath("sample.png"),"image",QString()});
        if(!analysis_probe.waitForStarted(1500)||!analysis_probe.waitForFinished(12000)){
            analysis_probe.kill();analysis_probe.waitForFinished(1000);return fail(__LINE__,"automatic PNG analysis timeout");
        }
        const auto automatic_evidence=QJsonDocument::fromJson(analysis_probe.readAllStandardOutput()).object();
        if(analysis_probe.exitCode()!=0||!automatic_evidence.value("review_only").toBool()||automatic_evidence.value("width").toInt()!=32){
            qWarning().noquote()<<QString::fromUtf8(analysis_probe.readAllStandardError());return fail(__LINE__,"automatic native image quality evidence");
        }
#endif
        QKeyEvent escape(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier);
        QApplication::sendEvent(items,&escape);
        if(!details->isHidden()||items->selectionModel()->hasSelection()||items->currentIndex().isValid())return fail(__LINE__,"escape releases file selection");
        if(!wait_grid(8))return fail(__LINE__,"eight columns restored");
#ifdef MEDIA_AUDIO_PLAYBACK
        // A real one-second H.264 baseline MP4, red 64x48 frames at 5 fps.
        const auto video_path=temp.filePath(QString::fromUtf8("video-\xE6\xB5\x8B\xE8\xAF\x95.mp4"));
        {
            QFile fixture(video_path);
            const auto bytes=QByteArray::fromBase64("AAAAIGZ0eXBpc29tAAACAGlzb21pc28yYXZjMW1wNDEAAAM3bW9vdgAAAGxtdmhkAAAAAAAAAAAAAAAAAAAD6AAAA+gAAQAAAQAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAgAAAmJ0cmFrAAAAXHRraGQAAAADAAAAAAAAAAAAAAABAAAAAAAAA+gAAAAAAAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAABAAAAAAEAAAAAwAAAAAAAkZWR0cwAAABxlbHN0AAAAAAAAAAEAAAPoAAAAAAABAAAAAAHabWRpYQAAACBtZGhkAAAAAAAAAAAAAAAAAAAoAAAAKABVxAAAAAAALWhkbHIAAAAAAAAAAHZpZGUAAAAAAAAAAAAAAABWaWRlb0hhbmRsZXIAAAABhW1pbmYAAAAUdm1oZAAAAAEAAAAAAAAAAAAAACRkaW5mAAAAHGRyZWYAAAAAAAAAAQAAAAx1cmwgAAAAAQAAAUVzdGJsAAAAuXN0c2QAAAAAAAAAAQAAAKlhdmMxAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAAAAEAAMABIAAAASAAAAAAAAAABFUxhdmM2MS4xOS4xMDEgbGlieDI2NAAAAAAAAAAAAAAAGP//AAAAL2F2Y0MBQsAK/+EAF2dCwArZBHsBEAAAAwAQAAADAKDxImSAAQAFaMuDyyAAAAAQcGFzcAAAAAEAAAABAAAAFGJ0cnQAAAAAAAACSAAAAAAAAAAYc3R0cwAAAAAAAAABAAAABQAACAAAAAAUc3RzcwAAAAAAAAABAAAAAQAAABxzdHNjAAAAAAAAAAEAAAABAAAABQAAAAEAAAAoc3RzegAAAAAAAAAAAAAABQAAACEAAAAKAAAACgAAAAoAAAAKAAAAFHN0Y28AAAAAAAAAAQAAA2cAAABhdWR0YQAAAFltZXRhAAAAAAAAACFoZGxyAAAAAAAAAABtZGlyYXBwbAAAAAAAAAAAAAAAACxpbHN0AAAAJKl0b28AAAAcZGF0YQAAAAEAAAAATGF2ZjYxLjcuMTAzAAAACGZyZWUAAABRbWRhdAAAAB1liIQEfEYoAApJxwABI5jgAC2tJycnXXXXXXXXgAAAAAZBmjgI+NgAAAAGQZpUAj42AAAABkGaYBDxsAAAAAZBmoA/xsA=");
            if(!fixture.open(QIODevice::WriteOnly)||fixture.write(bytes)!=bytes.size())return fail(__LINE__,"MP4 fixture creation");
        }
        QProcess video_probe;
        video_probe.start(QCoreApplication::applicationFilePath(),{"--library-thumbnail",video_path,"video",QString()});
        if(!video_probe.waitForStarted(2000)||!video_probe.waitForFinished(18000)){
            video_probe.kill();video_probe.waitForFinished(1000);return fail(__LINE__,"MP4 thumbnail process timeout");
        }
        const auto video_frame=LibraryThumbnails::parse_preview(video_probe.readAllStandardOutput());
        if(video_probe.exitStatus()!=QProcess::NormalExit||video_probe.exitCode()!=0||video_frame.isNull()){
            qWarning().noquote()<<QString::fromUtf8(video_probe.readAllStandardError());
            return fail(__LINE__,"real H264 MP4 thumbnail");
        }
        const auto red_pixel=video_frame.pixelColor(video_frame.width()/2,video_frame.height()/2);
        if(red_pixel.red()<180||red_pixel.green()>75||red_pixel.blue()>75)return fail(__LINE__,"MP4 decoded frame pixels");
#endif
        pages->setCurrentIndex(1);
        library_view_->set_library({});
        const auto fixture_path=temp.filePath("fixture.sqlite");
        const auto connection=QUuid::createUuid().toString(QUuid::Id128);
        QString fixture_error;
        bool built=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
            db.setDatabaseName(fixture_path);
            if(!db.open())fixture_error="Open database: "+db.lastError().text();
            else if(!db.transaction())fixture_error="Begin transaction: "+db.lastError().text();
            else {
                const auto exec=[&](const QString& sql,const QVariantList& values=QVariantList()){
                    QSqlQuery query(db);
                    if(!query.prepare(sql)){
                        fixture_error="Prepare: "+sql+" | "+query.lastError().text();return false;
                    }
                    for(qsizetype index=0;index<values.size();++index)
                        query.bindValue(static_cast<int>(index),values[index]);
                    if(!query.exec()){
                        fixture_error="Execute: "+sql+" | "+query.lastError().text();return false;
                    }
                    return true;
                };
                built=exec("CREATE TABLE metadata(key TEXT,value TEXT)")&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"status","complete"})&&
                    exec("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT,sha TEXT)")&&
                    exec("CREATE TABLE grouped(category TEXT,representative INTEGER,member INTEGER)")&&
                    exec("CREATE TABLE edge(a INTEGER,b INTEGER,kind TEXT,score REAL,evidence TEXT)")&&
                    exec("INSERT INTO edge VALUES(?,?,?,?,?)",{1,2,"still_sequence_frame_candidate",0.95,QString::fromLatin1(R"json({"catalog_left":1,"catalog_right":2,"still_sequence":{"full_file_match":false}})json")})&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"summary",QString::fromLatin1(R"json({"complete":true,"review_only":true,"mutation_authorized":false,"files":202,"exact_groups":1,"review_groups":0,"edges":201})json")})&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"library",temp.path()});
                for(int i=1;built&&i<=202;++i){
                    built=exec("INSERT INTO file VALUES(?,?,?)",{i,QString("%1.png").arg(i),QString(64,'a')});
                    if(built&&i>1)built=exec("INSERT INTO grouped VALUES(?,?,?)",{"exact",1,i});
                }
                if(built&&!db.commit()){
                    fixture_error="Commit: "+db.lastError().text();built=false;
                }
                if(!built)db.rollback();
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(connection);
        if(!built)return fail(__LINE__,qPrintable("review fixture creation: "+fixture_error));
        database_=fixture_path;review_root_=temp.path();library_->setText(review_root_);page_offset_=0;
        QList<MatchRow> matches;bool more_matches{};QString match_error;
        if(!match_page(database_,review_root_,0,matches,more_matches,match_error)||matches.size()!=1||more_matches||
            matches.front().kind!="still_sequence_frame_candidate"||matches.front().evidence.value("still_sequence").toObject().value("full_file_match").toBool(true))return fail(__LINE__,"partial frame evidence",match_error);
        if(match_page(database_,temp.filePath("missing"),0,matches,more_matches,match_error))return fail(__LINE__,"match database identity");
        load_groups();
        if(groups_->topLevelItemCount()!=200||!next_->isEnabled()||previous_->isEnabled()||
            queue->count()!=200||!overview_next_->isEnabled()||overview_previous_->isEnabled()||
            !overview_compare_->isEnabled()||!overview_archive_->isEnabled()||
            !compare_button->isEnabled()||!archive_selected_action->isEnabled()||!archive_exact_action->isEnabled()||
            !keeper_advice_action->isEnabled()||
            dashboard_values_.size()!=4||dashboard_values_[0]->text()!=QLocale().toString(202)||
            dashboard_values_[1]->text()!=QLocale().toString(1)||!dashboard_chart_->available()||
            dashboard_chart_->exact()!=1||dashboard_chart_->similar()!=0)return fail(__LINE__, "review counts and selected actions");
        auto* selected_row=groups_->currentItem();
        if(!selected_row)return fail(__LINE__,"selected row");
        selected_row->setText(0,"sequence");update_overview_detail();
        if(overview_archive_->isEnabled()||archive_selected_action->isEnabled()||archive_exact_action->isEnabled())return fail(__LINE__,"sequence archive isolation");
        selected_row->setText(0,"exact");update_overview_detail();
        const auto* indexed_count=library_view_->findChild<QLabel*>("libraryIndexedCount");
        if(!indexed_count||!indexed_count->text().contains(QLocale().toString(202)))return fail(__LINE__,"indexed library count");
        const auto snapshot=qEnvironmentVariable("MEDIA_DESKTOP_SNAPSHOT");
        if(!snapshot.isEmpty()){
            pages->setCurrentIndex(0);
            QApplication::processEvents();
            if(!grab().save(snapshot))return fail(__LINE__, "workspace screenshot");
            pages->setCurrentIndex(1);
        }
        overview_filter_->setCurrentIndex(2);
        if(queue->count()!=0||overview_compare_->isEnabled()||!compare_button->isEnabled()||
            archive_selected_action->isEnabled()||archive_exact_action->isEnabled())return fail(__LINE__, "filtered selection safety");
        overview_filter_->setCurrentIndex(0);
        if(queue->count()!=200||!overview_compare_->isEnabled())return fail(__LINE__, "restore review selection");
        queue->setCurrentRow(1);
        if(groups_->currentItem()!=groups_->topLevelItem(1))return fail(__LINE__, "selection synchronization");
        next_->click();
        if(groups_->topLevelItemCount()!=1||queue->count()!=1||next_->isEnabled()||!previous_->isEnabled())return fail(__LINE__, "next page");
        previous_->click();
        if(groups_->topLevelItemCount()!=200)return fail(__LINE__, "previous page");
        const auto original=review_root_;review_root_=temp.filePath("missing");load_groups();
        if(groups_->topLevelItemCount()!=0)return fail(__LINE__, "invalid review identity");
        review_root_=original;load_groups();invalidate_review();
        if(groups_->topLevelItemCount()!=0||queue->count()!=0||overview_compare_->isEnabled()||
            next_->isEnabled()||previous_->isEnabled()||
            dashboard_source_->text()!="No completed review"||dashboard_chart_->available()||
            !compare_button->isEnabled()||archive_selected_action->isEnabled()||
            archive_exact_action->isEnabled()||keeper_advice_action->isEnabled())return fail(__LINE__, "review invalidation");
        const auto audio_db=temp.filePath("audio.sqlite");
        const auto audio_connection=QUuid::createUuid().toString(QUuid::Id128);
        QString audio_error;
        bool audio_built=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",audio_connection);db.setDatabaseName(audio_db);
            if(!db.open())audio_error="Open database: "+db.lastError().text();
            else if(!db.transaction())audio_error="Begin transaction: "+db.lastError().text();
            else {
                const auto exec=[&](const QString& sql,const QVariantList& values=QVariantList()){
                    QSqlQuery query(db);
                    if(!query.prepare(sql)){
                        audio_error="Prepare: "+sql+" | "+query.lastError().text();return false;
                    }
                    for(qsizetype index=0;index<values.size();++index)
                        query.bindValue(static_cast<int>(index),values[index]);
                    if(!query.exec()){
                        audio_error="Execute: "+sql+" | "+query.lastError().text();return false;
                    }
                    return true;
                };
                audio_built=exec("CREATE TABLE metadata(key TEXT,value TEXT)")&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"status","complete"})&&
                    exec("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT)")&&
                    exec("INSERT INTO file VALUES(1,'a.wav'),(2,'b.wav')")&&
                    exec("CREATE TABLE edge(a INTEGER,b INTEGER,evidence TEXT)")&&
                    exec("INSERT INTO edge VALUES(1,2,'{}')")&&
                    exec("CREATE TABLE edit_edge(a INTEGER,b INTEGER,evidence TEXT)")&&
                    exec("INSERT INTO edit_edge VALUES(1,2,'{}')")&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"library",temp.path()});
                if(audio_built&&!db.commit()){
                    audio_error="Commit: "+db.lastError().text();audio_built=false;
                }
                if(!audio_built)db.rollback();
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(audio_connection);
        if(!audio_built)return fail(__LINE__,qPrintable("audio fixture creation: "+audio_error));
        QList<QStringList> rows;bool more{};QString error;
        if(!(audio_page(audio_db,temp.path(),0,rows,more,error)&&rows.size()==2&&!more&&
            !audio_page(audio_db,temp.filePath("missing"),0,rows,more,error)))return fail(__LINE__,"audio database qualification");
        const auto report=qEnvironmentVariable("MEDIA_DESKTOP_TEST_REPORT");
        if(!report.isEmpty()){
            QFile file(report);
            if(file.open(QIODevice::WriteOnly|QIODevice::Truncate))file.write("PASS\n");
        }
        return true;
    }
