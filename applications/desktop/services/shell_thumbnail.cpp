#include "shell_thumbnail.hpp"
#include "library_preview_runtime.hpp"
#include <QImage>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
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
QImage shell_thumbnail(const QString& source,bool cached_only){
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
    if(FAILED(cache->GetThumbnail(item.Get(),192,cached_only?WTS_INCACHEONLY:WTS_REQUIRESURROGATE,shared.GetAddressOf(),&flags,&id))||!shared)return {};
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
QImage ffmpeg_thumbnail(const QString& source){
    const auto executable=qEnvironmentVariable("MEDIA_LIBRARY_FFMPEG");
    const QFileInfo tool(executable);
    if(executable.isEmpty()||!tool.isAbsolute()||!tool.isFile()||tool.suffix().compare("exe",Qt::CaseInsensitive)!=0)return {};
    constexpr int edge=192;
    constexpr qsizetype expected=edge*edge*3;
    QByteArray output;
    QProcess decoder;
    decoder.setStandardErrorFile(QProcess::nullDevice());
    const QStringList args{"-nostdin","-hide_banner","-loglevel","error","-threads","1","-filter_threads","1",
        "-max_alloc","67108864","-protocol_whitelist","file,pipe",
        "-format_whitelist","mov,matroska,webm,avi,mpegts,mpeg,flv,asf,ogg,rm",
        "-i",source,"-map","0:v:0","-an","-sn","-dn","-frames:v","1",
        "-vf","scale=192:192:force_original_aspect_ratio=decrease,pad=192:192:(ow-iw)/2:(oh-ih)/2",
        "-pix_fmt","rgb24","-f","rawvideo","pipe:1"};
#ifdef Q_OS_WIN
    struct Job {HANDLE value=CreateJobObjectW(nullptr,nullptr);~Job(){if(value)CloseHandle(value);}} job;
    if(!job.value)return {};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_JOB_MEMORY|JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    limits.JobMemoryLimit=384ull*1024*1024;
    if(!SetInformationJobObject(job.value,JobObjectExtendedLimitInformation,&limits,static_cast<DWORD>(sizeof(limits))))return {};
#endif
    decoder.start(tool.absoluteFilePath(),args);
    if(!decoder.waitForStarted(800))return {};
#ifdef Q_OS_WIN
    const auto handle=OpenProcess(PROCESS_SET_QUOTA|PROCESS_TERMINATE,FALSE,static_cast<DWORD>(decoder.processId()));
    const bool assigned=handle&&AssignProcessToJobObject(job.value,handle);
    if(handle)CloseHandle(handle);
    if(!assigned&&decoder.state()!=QProcess::NotRunning){decoder.kill();decoder.waitForFinished(1000);return {};}
#endif
    QElapsedTimer elapsed;elapsed.start();
    while(decoder.state()!=QProcess::NotRunning&&elapsed.elapsed()<3500){
        decoder.waitForFinished(50);
        const auto bytes=decoder.readAllStandardOutput();
        if(output.size()+bytes.size()>expected){decoder.kill();decoder.waitForFinished(1000);return {};}
        output+=bytes;
    }
    if(decoder.state()!=QProcess::NotRunning){decoder.kill();decoder.waitForFinished(1000);return {};}
    const auto tail=decoder.readAllStandardOutput();
    if(output.size()+tail.size()>expected)return {};
    output+=tail;
    if(decoder.exitStatus()!=QProcess::NormalExit||decoder.exitCode()!=0||output.size()!=expected)return {};
    return QImage(reinterpret_cast<const uchar*>(output.constData()),edge,edge,edge*3,QImage::Format_RGB888).copy();
}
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
    // Image previews should use the same color policy as native analysis.
    // OS thumbnails remain an explicitly labeled compatibility fallback.
    if(!video){
        LibraryPreviewRuntime native_runtime;
        const auto command=native_runtime.command(canonical,false,arguments[4]);
        if(command.size()>=2){
            QProcess native;
            native.start(command.first(),command.mid(1));
            if(native.waitForStarted(1000)&&native.waitForFinished(12000)){
                const auto bytes=native.readAllStandardOutput();
                const auto evidence=QJsonDocument::fromJson(bytes).object();
                const QFileInfo after(canonical);
                if(native.exitStatus()==QProcess::NormalExit&&native.exitCode()==0&&bytes.size()<=1024*1024&&
                    evidence.value("review_only").toBool()&&!evidence.value("sample_domain").toString().isEmpty()&&
                    after.isFile()&&!after.isSymLink()&&after.size()==before_size&&after.lastModified()==before_modified)
                    return emit_bytes(bytes)?0:3;
            }else{native.kill();native.waitForFinished(1000);}
        }
    }
#ifdef Q_OS_WIN
    QImage image=shell_thumbnail(canonical,true);
    if(image.isNull()&&video)image=ffmpeg_thumbnail(canonical);
#ifdef MEDIA_AUDIO_PLAYBACK
    if(image.isNull()&&video)image=video_thumbnail(canonical);
#endif
    if(image.isNull())image=shell_thumbnail(canonical,false);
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

int run_library_analysis(const QStringList& arguments){
    if(arguments.size()!=5)return 2;
    const auto kind=arguments[3];
    if(kind!="image"&&kind!="video"&&kind!="video-dense"&&kind!="audio"&&kind!="precision"&&kind!="color")return 2;
    LibraryPreviewRuntime runtime;
    auto command=runtime.command(arguments[2],kind!="image"&&kind!="precision"&&kind!="color",arguments[4]);
    if(command.size()!=7){std::fprintf(stderr,"%s\n",qPrintable(runtime.error()));return 3;}
    const auto program=command.takeFirst();
    command[0]=(kind=="color"||kind=="precision")?"image-quality-appcontainer":kind=="video-dense"?"video-quality-dense-appcontainer":kind+"-quality-appcontainer";
    QProcess process;
    QByteArray output,error;
    bool overflow=false;
    constexpr qsizetype limit=1024*1024;
    const auto drain=[&]{
        const auto bytes=process.readAllStandardOutput();
        if(output.size()+bytes.size()>limit)overflow=true;else if(!overflow)output+=bytes;
        error=(error+process.readAllStandardError()).right(2048);
    };
    QObject::connect(&process,&QProcess::readyReadStandardOutput,&process,drain);
    QObject::connect(&process,&QProcess::readyReadStandardError,&process,drain);
    process.start(program,command);
    if(!process.waitForStarted(1500)){std::fprintf(stderr,"%s\n",qPrintable(process.errorString()));return 4;}
    // Native analysis owns its sandbox and timeout. Let an obsolete read-only
    // task finish so its private snapshot can be cleaned up normally.
    QElapsedTimer elapsed;elapsed.start();
    while(process.state()!=QProcess::NotRunning&&elapsed.elapsed()<180000){process.waitForFinished(250);drain();}
    if(process.state()!=QProcess::NotRunning){process.kill();process.waitForFinished(1000);std::fprintf(stderr,"Analysis timed out\n");return 5;}
    drain();
    if(overflow||process.exitCode()!=0||process.exitStatus()!=QProcess::NormalExit){
        std::fprintf(stderr,"%s\n",qPrintable(overflow?QString("Analysis output exceeded limit"):QString::fromUtf8(error)));return 5;
    }
    return emit_bytes(output)?0:6;
}
