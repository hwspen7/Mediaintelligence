#include "shell/main_window.hpp"
#include "services/runtime_check.hpp"
#include "services/shell_thumbnail.hpp"
#include "services/quick_scan.hpp"
#include <cstring>
#include <cstdio>
#include <QStandardPaths>
#include <QFontDatabase>
#include <QRawFont>
#include <QFontMetricsF>

namespace {
void configure_offscreen_fonts(){
#ifdef Q_OS_WIN
    // Windows offscreen QPA uses QFreeTypeFontDatabase, not the native
    // Windows font database. Point it at the installed fonts before
    // creating any QGuiApplication (including thumbnail helpers).
    if(!qEnvironmentVariable("QT_QPA_PLATFORM").startsWith("offscreen",Qt::CaseInsensitive))return;
    if(!qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR"))return;
    const auto directories=QStandardPaths::standardLocations(QStandardPaths::FontsLocation);
    for(const auto& path:directories){
        if(QFileInfo(QDir(path).filePath("segoeui.ttf")).isFile()){
            qputenv("QT_QPA_FONTDIR",QFile::encodeName(path));return;
        }
    }
    const auto windows=qEnvironmentVariable("SystemRoot",qEnvironmentVariable("WINDIR"));
    if(!windows.isEmpty()){
        const auto fonts=QDir(windows).filePath("Fonts");
        if(QFileInfo(fonts).isDir())qputenv("QT_QPA_FONTDIR",QFile::encodeName(fonts));
    }
#endif
}

void initialize_offscreen_font(){
#ifdef Q_OS_WIN
    if(QGuiApplication::platformName()!="offscreen")return;
    // Register the real Windows UI face explicitly if the platform's
    // directory scan did not resolve it. No font files are redistributed.
    QFont probe("Segoe UI");probe.setPixelSize(12);
    if(!QRawFont::fromFont(probe).isValid()||!QFontDatabase::families().contains("Segoe UI",Qt::CaseInsensitive)){
        QStringList directories=QStandardPaths::standardLocations(QStandardPaths::FontsLocation);
        const auto configured=qEnvironmentVariable("QT_QPA_FONTDIR");
        if(!configured.isEmpty())directories.prepend(configured);
        for(const auto& directory:directories){
            const auto path=QDir(directory).filePath("segoeui.ttf");
            if(QFileInfo(path).isFile()&&QFontDatabase::addApplicationFont(path)>=0)break;
        }
    }
    QFont ui("Segoe UI",9);QApplication::setFont(ui);
#endif
}
}

int main(int argc,char** argv){
    configure_offscreen_fonts();
    if(argc>1&&std::strcmp(argv[1],"--semantic-close-probe")==0){
        QCoreApplication probe(argc,argv);QTimer::singleShot(30000,&probe,&QCoreApplication::quit);return probe.exec();
    }
    if(argc>1&&std::strcmp(argv[1],"--scan-close-probe")==0){
        QCoreApplication probe(argc,argv);
        std::fputs("MI_SCAN_PROGRESS {\"stage\":\"Discovering media\",\"done\":25,\"total\":100}\n",stderr);
        std::fflush(stderr);
        QTimer::singleShot(30000,&probe,&QCoreApplication::quit);return probe.exec();
    }
    if(argc>1&&std::strcmp(argv[1],"--semantic-responsiveness-probe")==0){
        QCoreApplication probe(argc,argv);
        std::fputs("MI_SEMANTIC_PROGRESS {\"stage\":\"Classifying\",\"done\":25,\"total\":100,\"device\":\"cuda\"}\n",stderr);std::fflush(stderr);
        QTimer::singleShot(1600,&probe,&QCoreApplication::quit);return probe.exec();
    }
    if(argc>1&&std::strcmp(argv[1],"--scan-responsiveness-probe")==0){
        QCoreApplication probe(argc,argv);QTimer::singleShot(600,&probe,&QCoreApplication::quit);return probe.exec();
    }
    if(argc>1&&(std::strcmp(argv[1],"--storage-overview")==0||std::strcmp(argv[1],"--quick-scan")==0||std::strcmp(argv[1],"--quick-scan-worker")==0||std::strcmp(argv[1],"--quick-scan-isolation-probe")==0||
        std::strcmp(argv[1],"--quick-scan-probe-worker")==0)){
        QCoreApplication helper(argc,argv);return quick_scan::run(helper.arguments());
    }
    if(argc>1&&std::strcmp(argv[1],"--library-thumbnail-server")==0){
        QGuiApplication helper(argc,argv);return run_library_thumbnail_server();
    }
    if(argc>1&&std::strcmp(argv[1],"--library-thumbnail")==0){
        QGuiApplication helper(argc,argv);
        return run_library_thumbnail(helper.arguments());
    }
    if(argc>1&&std::strcmp(argv[1],"--library-analysis")==0){
        QCoreApplication helper(argc,argv);return run_library_analysis(helper.arguments());
    }
    QApplication app(argc,argv);
    initialize_offscreen_font();
#ifdef MEDIA_DASHBOARD_QUALIFICATION
    if(app.arguments().contains("--dashboard-e2e"))qputenv("MEDIA_DASHBOARD_TEST_PROFILE",QUuid::createUuid().toString(QUuid::WithoutBraces).toUtf8());
#endif
    Window window;window.show();
    if(app.arguments().contains("--dashboard-e2e")){
        QTimer::singleShot(0,&app,[&app,&window]{
            auto* home=dynamic_cast<HomePage*>(window.findChild<QWidget*>("homePage"));
            bool passed=false;
            if(app.arguments().size()==3&&home){
                const auto name=app.arguments()[2];
                if(name=="01_volume_utilization")passed=home->volume_utilization_e2e();
#ifdef MEDIA_DASHBOARD_QUALIFICATION
                else passed=home->metadata_dashboard_e2e(name);
#endif
            }
#ifdef MEDIA_DASHBOARD_QUALIFICATION
            if(quick_scan_authority::qualification_profile()){
                auto prefs=quick_scan_authority::preferences();prefs.clear();prefs.sync();
                passed=passed&&prefs.status()==QSettings::NoError&&prefs.allKeys().isEmpty();
            }else passed=false;
#endif
            app.exit(passed?0:1);
        });
        return app.exec();
    }
    if(app.arguments().contains("--self-test"))QTimer::singleShot(0,&app,[&app,&window]{app.exit(window.self_test()?0:1);});
    else if(app.arguments().contains("--business-self-test"))QTimer::singleShot(0,&app,[&app,&window]{app.exit(window.business_self_test()?0:1);});
    else if(app.arguments().contains("--thumbnail-self-test"))QTimer::singleShot(0,&app,[&app,&window]{app.exit(window.thumbnail_self_test()?0:1);});
    else if(app.arguments().contains("--smoke"))QTimer::singleShot(0,&app,[&app]{app.exit(desktop_runtime_check()?0:1);});
    return app.exec();
}
