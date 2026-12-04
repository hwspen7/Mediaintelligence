#include "library_preview_runtime.hpp"
#include <QCoreApplication>
#include <QStandardPaths>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QCryptographicHash>
#include <QProcess>

QStringList LibraryPreviewRuntime::command(const QString& source,bool video,const QString& configured_bin){
    error_.clear();
    const auto worker_name=video?"media_video_worker.exe":"media_bmp_worker.exe";
    QString cli,worker;
    for(const auto& candidate:{QCoreApplication::applicationDirPath(),configured_bin}){
        if(candidate.isEmpty())continue;
        const QDir directory(candidate);
        const auto cli_candidate=directory.absoluteFilePath("media_cli.exe");
        const auto worker_candidate=directory.absoluteFilePath(worker_name);
        if(QFileInfo(cli_candidate).isFile()&&QFileInfo(worker_candidate).isFile()){
            cli=cli_candidate;worker=worker_candidate;break;
        }
    }
    if(cli.isEmpty()){error_="Native preview runtime is unavailable";return {};}
    if(workspace_.isEmpty()){
        const auto configured_parent=qEnvironmentVariable("MEDIA_DESKTOP_PREVIEW_PARENT");
        const auto parent=configured_parent.isEmpty()?QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation):
            configured_parent;
        if(parent.isEmpty()||!QFileInfo(parent).isDir()){error_="Local preview storage is unavailable";return {};}
        const auto target=QDir(parent).absoluteFilePath("MediaIntelligence-Preview");
        if(!QFileInfo::exists(target)){
            if(attempted_){error_="Private preview initialization failed";return {};}
            attempted_=true;
            QProcess init;
            init.start(cli,{"workspace-init",target});
            if(!init.waitForStarted(1500)||!init.waitForFinished(4000)){
                init.kill();init.waitForFinished(1000);
                error_="Private preview initialization timed out";return {};
            }
            if(init.exitStatus()!=QProcess::NormalExit||init.exitCode()!=0){
                error_="Private preview initialization failed: "+QString::fromUtf8(init.readAllStandardError().left(512));
                return {};
            }
        }
        // The native preview command validates the workspace ACL and full layout
        // every time. Never repair, replace or weaken an existing directory.
        workspace_=target;
    }
    QFile artifact(worker);
    if(!artifact.open(QIODevice::ReadOnly)||artifact.size()<=0||artifact.size()>64*1024*1024){
        error_="Native preview worker is unavailable";return {};
    }
    const auto size=artifact.size();
    QCryptographicHash digest(QCryptographicHash::Sha256);
    if(!digest.addData(&artifact)||artifact.size()!=size){error_="Preview worker identity check failed";return {};}
    return {cli,video?"video-preview-appcontainer":"image-preview-appcontainer",workspace_,worker,
        QString::number(size),QString::fromLatin1(digest.result().toHex()),source};
}
