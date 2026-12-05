#include "shell/main_window.hpp"
#include "services/runtime_check.hpp"
#include "services/shell_thumbnail.hpp"
#include "services/quick_scan.hpp"
#include <cstring>

int main(int argc,char** argv){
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
