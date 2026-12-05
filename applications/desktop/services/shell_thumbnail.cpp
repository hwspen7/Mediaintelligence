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
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QLockFile>
#include <QCoreApplication>
#include <QRegularExpression>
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
#include <vector>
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

namespace {
constexpr qsizetype preview_limit=1024*1024;
bool contain_thumbnail_process(){
#ifdef Q_OS_WIN
    // The process owns this non-inheritable handle until OS process teardown.
    // Closing it early would terminate this process as well. Nested decoder
    // jobs remain independently enforced; no breakaway is allowed.
    const HANDLE job=CreateJobObjectW(nullptr,nullptr);
    if(!job)return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,static_cast<DWORD>(sizeof(limits)))||
        !AssignProcessToJobObject(job,GetCurrentProcess())){
        CloseHandle(job);return false;
    }
#endif
    return true;
}
bool valid_preview(const QByteArray& bytes){
    if(bytes.isEmpty()||bytes.size()>preview_limit)return false;
    const auto e=QJsonDocument::fromJson(bytes).object();
    const int w=e.value("width").toInt(),h=e.value("height").toInt();
    if(w<1||h<1||w>192||h>192)return false;
    const auto rgb=e.value("rgb_hex").toString().toLatin1();
    if(rgb.size()!=w*h*6)return false;
    static const QRegularExpression hex("^[0-9a-fA-F]+$"),sha("^[0-9a-f]{64}$");
    return hex.match(QString::fromLatin1(rgb)).hasMatch()&&
        (e.value("encoding").toString()=="shell_rgb8"||
        (e.value("review_only").toBool()&&sha.match(e.value("source_sha256").toString()).hasMatch()));
}
QByteArray shell_payload(const QImage& image){
    if(image.isNull())return {};
    const auto pixels=image.convertToFormat(QImage::Format_RGB888);
    QByteArray rgb;
    for(int row=0;row<pixels.height();++row)rgb.append(reinterpret_cast<const char*>(pixels.constScanLine(row)),pixels.width()*3);
    return QJsonDocument(QJsonObject{{"encoding","shell_rgb8"},{"sample_domain","shell_display_preview"},
        {"review_only",true},{"width",pixels.width()},{"height",pixels.height()},
        {"rgb_hex",QString::fromLatin1(rgb.toHex())}}).toJson(QJsonDocument::Compact);
}
bool unchanged(const QFileInfo& original,const QString& canonical){
    const QFileInfo after(canonical);
    return after.isFile()&&!after.isSymLink()&&after.canonicalFilePath()==canonical&&
        after.size()==original.size()&&after.lastModified()==original.lastModified()&&after.birthTime()==original.birthTime();
}
class NativePreviewBroker {
    QProcess process_;
    QStringList configuration_;
    unsigned requests_{};
    void stop(){
        if(process_.state()!=QProcess::NotRunning){process_.kill();process_.waitForFinished(1000);}
        configuration_.clear();requests_=0;
    }
public:
    ~NativePreviewBroker(){stop();}
    QByteArray request(const QStringList& command,bool video,const QString& mode){
        if(command.size()!=7)return {};
        const QStringList configuration{command[0],"thumbnail-broker",command[2],command[3],
            command[4],command[5],video?"video":"image"};
        if(configuration_!=configuration||requests_>=64||process_.state()!=QProcess::Running){
            stop();configuration_=configuration;
            process_.setStandardErrorFile(QProcess::nullDevice());
            process_.start(configuration.first(),configuration.mid(1));
            if(!process_.waitForStarted(1000)){stop();return {};}
        }
        const auto line=mode.toLatin1()+' '+command[6].toUtf8().toHex()+'\n';
        if(line.size()>256*1024||process_.write(line)!=line.size()){stop();return {};}
        ++requests_;
        QElapsedTimer elapsed;elapsed.start();
        QByteArray response;
        while(elapsed.elapsed()<12000){
            if(!process_.bytesAvailable()&&process_.state()!=QProcess::NotRunning)
                process_.waitForReadyRead(50);
            response+=process_.readAllStandardOutput();
            if(response.size()>preview_limit){stop();return {};}
            const auto end=response.indexOf('\n');
            if(end>=0){
                if(end!=response.size()-1){stop();return {};}
                return response.left(end).trimmed();
            }
            if(process_.state()==QProcess::NotRunning)break;
        }
        stop();return {};
    }
};
QByteArray native_payload(LibraryPreviewRuntime& runtime,const QString& source,bool video,const QString& bin,
    const QString& mode="full",NativePreviewBroker* broker=nullptr){
    auto command=runtime.command(source,video,bin);
    if(command.size()!=7)return {};
    if(broker){
        const auto bytes=broker->request(command,video,mode);
        if(!valid_preview(bytes))return {};
        const auto report=QJsonDocument::fromJson(bytes).object();
        if(!video&&report.value("sample_domain").toString().isEmpty())return {};
        return bytes;
    }
    if(mode=="scaled")command[1]="image-thumbnail-appcontainer";
    else if(mode=="stream")command[1]="image-thumbnail-stream-appcontainer";
    QProcess process;
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(command.first(),command.mid(1));
    QByteArray bytes;
    if(!process.waitForStarted(1000))return {};
    QElapsedTimer elapsed;elapsed.start();
    while(process.state()!=QProcess::NotRunning&&elapsed.elapsed()<12000){
        process.waitForFinished(50);bytes+=process.readAllStandardOutput();
        if(bytes.size()>preview_limit){process.kill();process.waitForFinished(1000);return {};}
    }
    if(process.state()!=QProcess::NotRunning){process.kill();process.waitForFinished(1000);return {};}
    bytes+=process.readAllStandardOutput();
    if(process.exitStatus()!=QProcess::NormalExit||process.exitCode()!=0||!valid_preview(bytes))return {};
    const auto e=QJsonDocument::fromJson(bytes).object();
    if(!video&&e.value("sample_domain").toString().isEmpty())return {};
    return QJsonDocument(e).toJson(QJsonDocument::Compact);
}
QByteArray thumbnail_payload(const QString& path,const QString& kind,const QString& bin,LibraryPreviewRuntime& runtime,bool grid,NativePreviewBroker* broker=nullptr){
    const QFileInfo source(path);
    const auto canonical=source.canonicalFilePath();
    if(!source.isFile()||source.isSymLink()||canonical.isEmpty()||(kind!="image"&&kind!="video"&&kind!="audio"))return {};
    const bool video=kind=="video";
    static_cast<void>(source.size());static_cast<void>(source.lastModified());static_cast<void>(source.birthTime());
    QByteArray bytes;
    if(kind=="audio"){
#ifdef Q_OS_WIN
        // Ask only for a real shell thumbnail, not an icon. The Windows
        // surrogate may expose album art for supported audio containers.
        // Never start audio playback or full decoding for the cover.
        bytes=shell_payload(shell_thumbnail(canonical,true));
        if(bytes.isEmpty())bytes=shell_payload(shell_thumbnail(canonical,false));
#endif
        return unchanged(source,canonical)&&valid_preview(bytes)?bytes:QByteArray{};
    }
#ifdef Q_OS_WIN
    // Browser thumbnails are display previews only. Prefer the existing OS
    // thumbnail cache, and request the bounded OS surrogate for grid misses.
    // The strict one-shot details/analysis path retains native image priority.
    if(grid||video)bytes=shell_payload(shell_thumbnail(canonical,true));
    static const QStringList scaled_formats{"webp","jpg","jpeg","jpe","jfif","png","bmp","tif","tiff","jxr","wdp","hdp"};
    if(bytes.isEmpty()&&grid&&!video&&scaled_formats.contains(source.suffix().toLower()))
        bytes=native_payload(runtime,canonical,false,bin,"scaled",broker);
    if(bytes.isEmpty()&&grid&&!video)bytes=shell_payload(shell_thumbnail(canonical,false));
#endif
    if(bytes.isEmpty()&&!video&&grid)bytes=native_payload(runtime,canonical,false,bin,"stream",broker);
    if(bytes.isEmpty()&&!video)bytes=native_payload(runtime,canonical,false,bin,"full",broker);
#ifdef Q_OS_WIN
    if(bytes.isEmpty()&&video)bytes=shell_payload(ffmpeg_thumbnail(canonical));
#ifdef MEDIA_AUDIO_PLAYBACK
    if(bytes.isEmpty()&&video)bytes=shell_payload(video_thumbnail(canonical));
#endif
    if(bytes.isEmpty()&&(!grid||video))bytes=shell_payload(shell_thumbnail(canonical,false));
#endif
    if(bytes.isEmpty()&&video)bytes=native_payload(runtime,canonical,true,bin,"full",broker);
    if(!unchanged(source,canonical)||!valid_preview(bytes))return {};
    return bytes;
}

// Non-authoritative display cache. Never use this data for fingerprints,
// analysis, or mutation authorization. Decode only validated bounded RGB.
const QByteArray missing_audio_art=R"({"audio_art_unavailable":true})";
class PreviewDiskCache {
    QString root_;
    unsigned writes_{};
    static constexpr qint64 maximum_bytes=2ll*1024*1024*1024;
    static constexpr int maximum_entries=16384;
public:
    PreviewDiskCache(){
        const auto parent=qEnvironmentVariable("MEDIA_DESKTOP_THUMBNAIL_CACHE",QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
        if(parent.isEmpty())return;
        const auto candidate=QDir(parent).filePath("thumbnail-display");
        if(QDir().mkpath(candidate)&&QFileInfo(candidate).isDir()&&!QFileInfo(candidate).isSymLink())root_=candidate;
    }
    QString key(const QFileInfo& source,const QString& kind,const QString& bin)const{
        if(root_.isEmpty()||!source.isFile()||source.isSymLink())return {};
        const QFileInfo build(QCoreApplication::applicationFilePath());
        const auto material=QString("display-preview-2\n")+source.canonicalFilePath()+'\n'+
            QString::number(source.size())+'\n'+QString::number(source.lastModified().toMSecsSinceEpoch())+'\n'+
            QString::number(source.birthTime().toMSecsSinceEpoch())+'\n'+kind+'\n'+bin+'\n'+
            QString::number(build.size())+'\n'+QString::number(build.lastModified().toMSecsSinceEpoch());
        return QDir(root_).filePath(QString::fromLatin1(QCryptographicHash::hash(material.toUtf8(),QCryptographicHash::Sha256).toHex())+".json");
    }
    QByteArray load(const QString& path,bool audio=false)const{
        if(path.isEmpty())return {};
        const QFileInfo info(path);
        if(!info.isFile()||info.isSymLink()||info.size()<=0||info.size()>preview_limit)return {};
        QFile file(path);if(!file.open(QIODevice::ReadOnly))return {};
        const auto bytes=file.read(preview_limit+1);
        if(audio&&bytes==missing_audio_art){
            const auto age=info.lastModified().secsTo(QDateTime::currentDateTime());
            return age>=0&&age<3600?bytes:QByteArray{};
        }
        if(!valid_preview(bytes))return {};
        return QJsonDocument(QJsonDocument::fromJson(bytes).object()).toJson(QJsonDocument::Compact);
    }
    void store(const QString& path,const QByteArray& bytes,bool audio=false){
        if(path.isEmpty()||(!valid_preview(bytes)&&!(audio&&bytes==missing_audio_art))||QFileInfo(path).isSymLink())return;
        QSaveFile file(path);file.setDirectWriteFallback(false);
        if(file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit()){
            if(++writes_==1||writes_%64==0)prune();
        }
    }
private:
    void prune(){
        QLockFile lock(QDir(root_).filePath("eviction.lock"));
        if(!lock.tryLock(0))return;
        const auto entries=QDir(root_).entryInfoList({"*.json"},QDir::Files|QDir::NoSymLinks,QDir::Time);
        qint64 total=0;int retained=0;
        for(const auto& entry:entries){
            const auto size=entry.size();
            if(size<=0||size>preview_limit||retained>=maximum_entries||total+size>maximum_bytes)
                QFile::remove(entry.absoluteFilePath());
            else{total+=size;++retained;}
        }
    }
};
}

int run_library_thumbnail(const QStringList& arguments){
    if(arguments.size()!=5||!contain_thumbnail_process())return 2;
    LibraryPreviewRuntime runtime;
    if(arguments[3]=="audio"){
        const QFileInfo source(arguments[2]);
        const auto canonical=source.canonicalFilePath();
        if(canonical.isEmpty()||!source.isFile()||source.isSymLink())return 3;
        PreviewDiskCache cache;
        const auto key=cache.key(source,"audio",arguments[4]);
        auto bytes=cache.load(key,true);
        if(bytes.isEmpty()){
            bytes=thumbnail_payload(canonical,"audio",arguments[4],runtime,false);
            if(unchanged(source,canonical))cache.store(key,bytes.isEmpty()?missing_audio_art:bytes,true);
        }
        if(!unchanged(source,canonical)||bytes.isEmpty()||bytes==missing_audio_art)return 3;
        return emit_bytes(bytes)?0:4;
    }
    const auto bytes=thumbnail_payload(arguments[2],arguments[3],arguments[4],runtime,false);
    return bytes.isEmpty()?3:emit_bytes(bytes)?0:4;
}

int run_library_thumbnail_server(){
    if(!contain_thumbnail_process())return 2;
    LibraryPreviewRuntime runtime;
    PreviewDiskCache cache;
    NativePreviewBroker broker;
    std::vector<char> input(256*1024+2);
    for(unsigned request=0;request<64;++request){
        if(!std::fgets(input.data(),static_cast<int>(input.size()),stdin))return std::feof(stdin)?0:2;
        const QByteArray line(input.data());
        if(!line.endsWith('\n')||line.size()>256*1024)return 2;
        const auto message=QJsonDocument::fromJson(line).object();
        const auto path=message.value("source").toString(),kind=message.value("kind").toString(),bin=message.value("bin").toString();
        const QFileInfo source(path);
        const auto canonical=source.canonicalFilePath();
        QByteArray bytes;
        if(!canonical.isEmpty()&&source.isFile()&&!source.isSymLink()&&(kind=="image"||kind=="video"||kind=="audio")){
            const auto key=cache.key(source,kind,bin);
            const bool audio=kind=="audio";
            bytes=cache.load(key,audio);
            if(bytes.isEmpty()){
                bytes=thumbnail_payload(canonical,kind,bin,runtime,true,&broker);
                if(unchanged(source,canonical)&&(!bytes.isEmpty()||audio))
                    cache.store(key,bytes.isEmpty()?missing_audio_art:bytes,audio);
            }
            if(bytes==missing_audio_art||!unchanged(source,canonical))bytes.clear();
        }
        if(bytes.isEmpty())bytes="{}";
        if(!emit_bytes(bytes+'\n'))return 3;
    }
    return 0;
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
