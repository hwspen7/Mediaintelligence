#include "shell_thumbnail.hpp"
#include "library_preview_runtime.hpp"
#include <QImage>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QDateTime>
#include <QDir>
#ifdef MEDIA_AUDIO_PLAYBACK
#include <QMediaPlayer>
#include <QVideoSink>
#include <QVideoFrame>
#include <QEventLoop>
#include <QTimer>
#include <QUrl>
#endif
#include <cstdio>
#include <cstring>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <thumbcache.h>
#include <wrl/client.h>
#endif

namespace {
#ifdef Q_OS_WIN
QImage shell_thumbnail(const QString& source){
    const HRESULT initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    if(FAILED(initialized))return {};
    struct Apartment{~Apartment(){CoUninitialize();}} apartment;
    static_cast<void>(apartment);
    Microsoft::WRL::ComPtr<IShellItem> item;
    const auto native=QDir::toNativeSeparators(source).toStdWString();
    if(FAILED(SHCreateItemFromParsingName(native.c_str(),nullptr,IID_PPV_ARGS(item.GetAddressOf()))))return {};
    Microsoft::WRL::ComPtr<IThumbnailCache> cache;
    if(FAILED(CoCreateInstance(CLSID_LocalThumbnailCache,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(cache.GetAddressOf()))))return {};
    Microsoft::WRL::ComPtr<ISharedBitmap> shared;
    WTS_CACHEFLAGS flags{};
    WTS_THUMBNAILID id{};
    // Never load the actual format handler in this process. Use the OS surrogate.
    if(FAILED(cache->GetThumbnail(item.Get(),192,WTS_REQUIRESURROGATE,shared.GetAddressOf(),&flags,&id))||!shared)return {};
    HBITMAP bitmap{};
    if(FAILED(shared->GetSharedBitmap(&bitmap))||!bitmap)return {};
    BITMAP dimensions{};
    if(GetObjectW(bitmap,static_cast<int>(sizeof(dimensions)),&dimensions)!=static_cast<int>(sizeof(dimensions)))return {};
    if(dimensions.bmWidth<=0||dimensions.bmHeight<=0||dimensions.bmWidth>1024||dimensions.bmHeight>1024)return {};
    const int width=static_cast<int>(dimensions.bmWidth),height=static_cast<int>(dimensions.bmHeight);
    QImage pixels(width,height,QImage::Format_RGB32);
    if(pixels.isNull())return {};
    BITMAPINFO info{};
    info.bmiHeader.biSize=static_cast<DWORD>(sizeof(BITMAPINFOHEADER));
    info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    const HDC dc=GetDC(nullptr);
    if(!dc)return {};
    const int copied=GetDIBits(dc,bitmap,0,static_cast<UINT>(height),pixels.bits(),&info,DIB_RGB_COLORS);
    ReleaseDC(nullptr,dc);
    if(copied!=height)return {};
    if(width>192||height>192)pixels=pixels.scaled(192,192,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    return pixels.convertToFormat(QImage::Format_RGB888);
}
#endif
#ifdef MEDIA_AUDIO_PLAYBACK
QImage video_thumbnail(const QString& source){
    QMediaPlayer player;
    QVideoSink sink;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QImage image;
    QObject::connect(&timeout,&QTimer::timeout,&loop,&QEventLoop::quit);
    QObject::connect(&player,&QMediaPlayer::errorOccurred,&loop,[&](QMediaPlayer::Error,const QString& error){
        std::fprintf(stderr,"Multimedia: %s\n",qPrintable(error));loop.quit();
    });
    QObject::connect(&sink,&QVideoSink::videoFrameChanged,&loop,[&](const QVideoFrame& frame){
        if(!frame.isValid()||frame.width()<=0||frame.height()<=0||frame.width()>8192||frame.height()>8192)return;
        const auto decoded=frame.toImage();
        if(decoded.isNull())return;
        image=decoded.scaled(192,192,Qt::KeepAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB888);
        loop.quit();
    });
    player.setVideoSink(&sink);
    timeout.start(6000);
    player.setSource(QUrl::fromLocalFile(source));
    player.play();
    if(image.isNull()&&timeout.isActive()&&player.error()==QMediaPlayer::NoError)loop.exec();
    player.stop();
    return image;
}
#endif
bool emit_bytes(const QByteArray& bytes){
    return std::fwrite(bytes.constData(),1,static_cast<std::size_t>(bytes.size()),stdout)==static_cast<std::size_t>(bytes.size())&&std::fflush(stdout)==0;
}
}

int run_library_thumbnail(const QStringList& arguments){
    if(arguments.size()!=5)return 2;
    const QFileInfo source(arguments[2]);
    const auto canonical=source.canonicalFilePath();
    const auto before_size=source.size();
    const auto before_modified=source.lastModified();
    if(!source.isFile()||source.isSymLink()||canonical.isEmpty())return 2;
    const bool video=arguments[3]=="video";
    if(!video&&arguments[3]!="image")return 2;
#ifdef Q_OS_WIN
    QImage image;
#ifdef MEDIA_AUDIO_PLAYBACK
    if(video)image=video_thumbnail(canonical);
#endif
    if(image.isNull())image=shell_thumbnail(canonical);
    if(!image.isNull()){
        const QFileInfo after(canonical);
        if(!after.isFile()||after.isSymLink()||after.size()!=before_size||after.lastModified()!=before_modified)return 3;
        QByteArray rgb;
        for(int row=0;row<image.height();++row)rgb.append(reinterpret_cast<const char*>(image.constScanLine(row)),image.width()*3);
        const QJsonObject object{{"encoding","shell_rgb8"},{"width",image.width()},{"height",image.height()},
            {"rgb_hex",QString::fromLatin1(rgb.toHex())}};
        return emit_bytes(QJsonDocument(object).toJson(QJsonDocument::Compact))?0:3;
    }
#endif
    // Fall back to the existing AppContainer path if the OS provider has no
    // thumbnail. This is still outside the GUI process.
    LibraryPreviewRuntime runtime;
    const auto command=runtime.command(canonical,video,arguments[4]);
    if(command.size()<2){
        std::fprintf(stderr,"%s\n",qPrintable(runtime.error()));return 4;
    }
    QProcess process;
    process.start(command.first(),command.mid(1));
    if(!process.waitForStarted(1000)||!process.waitForFinished(12000)){
        process.kill();process.waitForFinished(1000);return 5;
    }
    const auto bytes=process.readAllStandardOutput();
    if(process.exitStatus()!=QProcess::NormalExit||process.exitCode()!=0||bytes.size()>1024*1024){
        std::fprintf(stderr,"%s\n",qPrintable(QString::fromUtf8(process.readAllStandardError().left(512))));return 6;
    }
    return emit_bytes(bytes)?0:7;
}
