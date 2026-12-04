#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"
#include <QEventLoop>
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
    // Exercise the real desktop service, asynchronous task controller and
    // final evidence dialog, rather than substituting a direct CLI test.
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
    if(!operation("Read-only inventory",[this]{inspect_read_only_inventory();}))
        return fail("read-only inventory dispatch");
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
    if(!operation("Exact duplicate review",[this]{inspect_exact_duplicates();}))
        return fail("exact duplicate dispatch");
    const auto duplicates=QDir(workspace).entryList({"exact-duplicates-*.txt"},QDir::Files);
    if(duplicates.size()!=1)return fail("exact duplicate publication");
    {
        QFile report(QDir(workspace).filePath(duplicates[0]));
        if(!report.open(QIODevice::ReadOnly)||report.readLine().trimmed()!="Verified groups: 1"||
            report.readLine().trimmed()!="Members: 2")return fail("exact duplicate counts");
    }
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
    if(evidence_hash(image)!=sha||evidence_hash(copy)!=sha||!QDir(workspace).entryList({"*.partial"},QDir::Files).isEmpty())
        return fail("source preservation or unpublished evidence");
    std::fprintf(stdout,"Desktop business integration: PASS (inventory, exact duplicates, capabilities, native raster)\n");
    std::fflush(stdout);return true;
}
