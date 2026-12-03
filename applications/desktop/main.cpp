#include "shell/main_window.hpp"
#include "services/runtime_check.hpp"

int main(int argc,char** argv){
    QApplication app(argc,argv);Window window;window.show();
    if(app.arguments().contains("--self-test"))QTimer::singleShot(0,&app,[&app,&window]{app.exit(window.self_test()?0:1);});
    else if(app.arguments().contains("--smoke"))QTimer::singleShot(0,&app,[&app]{app.exit(desktop_runtime_check()?0:1);});
    return app.exec();
}
