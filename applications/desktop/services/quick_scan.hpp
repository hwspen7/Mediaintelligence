#pragma once
#include "quick_scan_authority.hpp"
#include "quick_scan_process.hpp"
#include <QCoreApplication>
#include <QThread>
#include <QStandardPaths>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include <QHash>
#include <QElapsedTimer>
#include <QStringList>
#include <array>
#include <cstdio>
#include <limits>
#include <vector>
#include <cstddef>
#include <cstdint>
#include "../../../interfaces/storage_engine/media_formats.hpp"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace quick_scan {
inline QStringList locations(){
    QStringList result;
    for(const auto kind:{QStandardPaths::PicturesLocation,QStandardPaths::MoviesLocation,
        QStandardPaths::MusicLocation,QStandardPaths::DownloadLocation}){
        const auto value=QStandardPaths::writableLocation(kind);
        if(!value.isEmpty()){
            const auto path=QDir::cleanPath(QDir::fromNativeSeparators(value));
            if(!result.contains(path,Qt::CaseInsensitive))result<<path;
        }
    }
    return result;
}
inline bool allowed(const QString& root,const QStringList& approved){
    return !root.isEmpty()&&approved.contains(root,Qt::CaseInsensitive)&&
        locations().contains(root,Qt::CaseInsensitive);
}
struct Totals{
    std::array<quint64,3> files{},bytes{};
    quint64 skipped{},errors{},visited{},queries{};
    quint64 remaining{2000000};
    qint64 milliseconds{60000},last_check{};
    QString generation,run_id,root_identity;
    bool revoked{},identity_changed{};
    bool bounded{};
    QElapsedTimer clock;
    bool checkpoint(){
        if(clock.elapsed()>=milliseconds){bounded=true;return false;}
        if(!generation.isEmpty()&&(last_check==0||clock.elapsed()-last_check>=250)){
            last_check=clock.elapsed()+1;
            if(!quick_scan_authority::live(generation,run_id)){revoked=true;bounded=true;return false;}
        }
        return !bounded;
    }
    bool budget(){
        if(visited>=remaining||!checkpoint()){bounded=true;return false;}
        ++visited;
        // Bound metadata traversal rate without changing system-wide I/O policy.
        if(visited%128==0){
            const auto target=static_cast<qint64>(visited/128)*5;
            if(target>clock.elapsed())QThread::msleep(static_cast<unsigned long>(qMin<qint64>(target-clock.elapsed(),5)));
        }
        return true;
    }
    bool query(){
        if(!checkpoint())return false;
        ++queries;
        if(queries%16==0)QThread::msleep(5);
        return checkpoint();
    }
    void add(const QString& name,quint64 size){
        const auto dot=name.lastIndexOf('.');
        if(dot<0)return;
        const auto utf8=name.mid(dot).toLower().toUtf8();
        const auto* f=media::find_format(std::u8string_view(reinterpret_cast<const char8_t*>(utf8.constData()),static_cast<std::size_t>(utf8.size())));
        if(!f)return;
        const auto i=f->family==media::FormatFamily::image?0u:f->family==media::FormatFamily::video?1u:2u;
        if(size>static_cast<quint64>(std::numeric_limits<qint64>::max())||bytes[i]>static_cast<quint64>(std::numeric_limits<qint64>::max())-size){bounded=true;return;}
        ++files[i];bytes[i]+=size;
    }
    QJsonObject json()const{
        QJsonArray types;
        for(unsigned i=0;i<3;++i)types.append(QJsonObject{{"files",static_cast<qint64>(files[i])},{"bytes",static_cast<qint64>(bytes[i])}});
        return {{"types",types},{"skipped",static_cast<qint64>(skipped)},{"errors",static_cast<qint64>(errors)},
            {"complete",!bounded&&errors==0},{"limited",bounded}};
    }
};
#ifdef Q_OS_WIN
// No file contents are opened. Directory handles deny write/delete sharing,
// preventing a checked directory from being renamed or changed into a junction
// while its descendants are enumerated. Unavailable handles fail closed.
struct Handle{
    HANDLE value{INVALID_HANDLE_VALUE};
    explicit Handle(HANDLE v):value(v){}
    ~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
};
inline constexpr DWORD excluded=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_HIDDEN|
    FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_OFFLINE|0x00040000u|0x00400000u;
inline bool safe_directory(HANDLE h){
    BY_HANDLE_FILE_INFORMATION info{};
    return h!=INVALID_HANDLE_VALUE&&GetFileInformationByHandle(h,&info)&&
        (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(info.dwFileAttributes&excluded);
}
inline QString extended(const QString& path){
    return QStringLiteral("\\\\?\\")+QDir::toNativeSeparators(path);
}
inline bool same_path(HANDLE handle,const QString& path){
    wchar_t buffer[32768]{};
    const auto length=GetFinalPathNameByHandleW(handle,buffer,32768,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    if(!length||length>=32768)return false;
    auto actual=QDir::fromNativeSeparators(QString::fromWCharArray(buffer,static_cast<int>(length)));
    const auto expected=QDir::fromNativeSeparators(extended(path));
    if(actual.endsWith('/')&&actual.size()>7)actual.chop(1);
    return actual.compare(expected,Qt::CaseInsensitive)==0;
}
inline QString volume_key(const QString& root){
    wchar_t buffer[128]{};
    const auto native=QDir::toNativeSeparators(root).toStdWString();
    if(!GetVolumeNameForVolumeMountPointW(native.c_str(),buffer,128))return {};
    return QString::fromWCharArray(buffer).toCaseFolded();
}
inline QString directory_identity(HANDLE handle,const QString& path){
    BY_HANDLE_FILE_INFORMATION info{};
    if(!safe_directory(handle)||!same_path(handle,path)||!GetFileInformationByHandle(handle,&info))return {};
    const auto volume=volume_key(path.left(3).toUpper());
    if(volume.isEmpty())return {};
    const auto index=(static_cast<quint64>(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
    if(!index)return {};
    return volume+"|"+QString::number(static_cast<quint32>(info.dwVolumeSerialNumber),16)+"|"+QString::number(index,16);
}
inline QString identity_volume(const QString& identity){return identity.section('|',0,0);}
inline bool excluded_name(const QString& name){
    static const QStringList names{"Windows","Program Files","Program Files (x86)","ProgramData",
        "System Volume Information","$Recycle.Bin","AppData"};
    return names.contains(name,Qt::CaseInsensitive);
}
inline void enumerate(const QString& path,Totals& totals,unsigned depth){
    if(depth>128){++totals.errors;return;}
    if(!totals.query())return;
    const auto native=extended(path).toStdWString();
    const Handle directory(CreateFileW(native.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!safe_directory(directory.value)||!same_path(directory.value,path)){++totals.errors;return;}
    if(depth==0&&!totals.root_identity.isEmpty()&&directory_identity(directory.value,path)!=totals.root_identity){
        totals.identity_changed=true;totals.bounded=true;return;
    }
    // Enumerate through the validated directory handle rather than a wildcard
    // path. This avoids a second path traversal and never opens file contents.
    std::vector<std::uint64_t> buffer(8192);
    const auto extent=buffer.size()*sizeof(std::uint64_t);
    for(;;){
        if(!totals.query())return;
        if(!GetFileInformationByHandleEx(directory.value,FileIdBothDirectoryInfo,buffer.data(),static_cast<DWORD>(extent))){
            if(GetLastError()!=ERROR_NO_MORE_FILES)++totals.errors;
            return;
        }
        std::size_t offset=0;
        for(;;){
            constexpr auto header=offsetof(FILE_ID_BOTH_DIR_INFO,FileName);
            if(offset>extent-header){++totals.errors;return;}
            const auto* entry=reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(reinterpret_cast<const std::byte*>(buffer.data())+offset);
            if(entry->FileNameLength%sizeof(wchar_t)||entry->FileNameLength>extent-offset-header){
                ++totals.errors;return;
            }
            const auto name=QString::fromWCharArray(entry->FileName,static_cast<int>(entry->FileNameLength/sizeof(wchar_t)));
            if(name!="."&&name!=".."){
                if(!totals.budget())return;
                if(name.isEmpty()||name.contains('/')||name.contains('\\')||name.contains(':')){
                    ++totals.errors;return;
                }
                if(entry->FileAttributes&excluded||excluded_name(name))++totals.skipped;
                else if(entry->FileAttributes&FILE_ATTRIBUTE_DIRECTORY)enumerate(path+"/"+name,totals,depth+1);
                else if(entry->EndOfFile.QuadPart<0){++totals.errors;}
                else totals.add(name,static_cast<quint64>(entry->EndOfFile.QuadPart));
                if(totals.bounded)return;
            }
            if(!entry->NextEntryOffset)break;
            if(entry->NextEntryOffset<header||entry->NextEntryOffset%alignof(FILE_ID_BOTH_DIR_INFO)||
                entry->NextEntryOffset>extent-offset-header){++totals.errors;return;}
            offset+=entry->NextEntryOffset;
        }
    }
}
inline void lock_ancestors(const QString& path,const QStringList& parts,qsizetype index,Totals& totals){
    if(!totals.checkpoint())return;
    if(index==parts.size()){enumerate(path,totals,0);return;}
    const auto native=extended(path).toStdWString();
    const Handle ancestor(CreateFileW(native.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    // The volume root may carry a system/hidden flag; never follow a reparse point.
    BY_HANDLE_FILE_INFORMATION info{};
    if(ancestor.value==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(ancestor.value,&info)||
        !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||!same_path(ancestor.value,path)||
        (index>1&&(info.dwFileAttributes&excluded))){++totals.errors;return;}
    const auto name=parts[index];
    if(excluded_name(name)){++totals.errors;return;}
    lock_ancestors(path+(path.endsWith('/')?QString():QString("/"))+name,parts,index+1,totals);
}
// Resolve the selected directory only, holding each verified ancestor until
// the next component is opened. Never enumerate a folder during consent.
inline QString root_identity_at(const QString& path,const QStringList& parts,qsizetype index){
    const auto native=extended(path).toStdWString();
    const Handle h(CreateFileW(native.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(index==parts.size())return directory_identity(h.value,path);
    BY_HANDLE_FILE_INFORMATION info{};
    if(h.value==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(h.value,&info)||
        !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||
        !same_path(h.value,path)||(index>1&&(info.dwFileAttributes&excluded)))return {};
    const auto name=parts[index];
    if(excluded_name(name))return {};
    return root_identity_at(path+(path.endsWith('/')?QString():QString("/"))+name,parts,index+1);
}
inline bool fixed_path(const QString& path){
    return path.size()>3&&path[0].isLetter()&&path[1]==':'&&path[2]=='/'&&
        path==QDir::cleanPath(path)&&!path.mid(2).contains(':')&&!path.contains('\\')&&
        GetDriveTypeW(QDir::toNativeSeparators(path.left(3)).toStdWString().c_str())==DRIVE_FIXED;
}
inline QString root_identity(const QString& path){
    if(!fixed_path(path))return {};
    return root_identity_at(path.left(3).toUpper(),path.split('/',Qt::SkipEmptyParts),1);
}
inline QJsonArray devices(){
    QJsonArray result;
    const auto mask=GetLogicalDrives();
    for(unsigned i=0;i<26;++i){
        if(!(mask&(1ul<<i)))continue;
        const auto root=QString(QChar(static_cast<char16_t>('A'+i)))+":/";
        const auto native=QDir::toNativeSeparators(root).toStdWString();
        const auto type=GetDriveTypeW(native.c_str());
        if(type!=DRIVE_FIXED&&type!=DRIVE_REMOVABLE)continue;
        ULARGE_INTEGER available{},capacity{},free{};
        if(!GetDiskFreeSpaceExW(native.c_str(),&available,&capacity,&free)||!capacity.QuadPart||
            free.QuadPart>capacity.QuadPart||capacity.QuadPart>static_cast<quint64>(std::numeric_limits<qint64>::max()))continue;
        wchar_t label[261]{},filesystem[261]{};
        GetVolumeInformationW(native.c_str(),label,261,nullptr,nullptr,nullptr,filesystem,261);
        result.append(QJsonObject{{"root",root},{"label",QString::fromWCharArray(label)},
            {"filesystem",QString::fromWCharArray(filesystem)},{"removable",type==DRIVE_REMOVABLE},{"volume_id",volume_key(root)},
            {"capacity",static_cast<qint64>(capacity.QuadPart)},{"free",static_cast<qint64>(free.QuadPart)},
            {"available",static_cast<qint64>(available.QuadPart)}});
    }
    return result;
}
inline QJsonObject scan(const QStringList& roots,const QJsonObject& request={}){
    const auto generation=request.value("generation").toString();
    const auto run_id=request.value("run_id").toString();
    const auto grants=request.value("roots").toObject();
    if(!quick_scan_authority::authorized(request,quick_scan_authority::load())||!quick_scan_authority::live(generation,run_id))return {};
    if(roots.isEmpty()||roots.size()>4)return {};
    QStringList unique;
    for(const auto& root:roots){
        if(!allowed(root,grants.keys())||!fixed_path(root)||grants.value(root).toString()!=root_identity(root))return {};
        for(const auto& prior:unique)
            if(root.compare(prior,Qt::CaseInsensitive)==0||root.startsWith(prior+"/",Qt::CaseInsensitive)||
                prior.startsWith(root+"/",Qt::CaseInsensitive))return {};
        unique<<root;
    }
    QJsonObject volumes;
    QHash<QString,QString> volume_roots;
    Totals overall;overall.clock.start();overall.generation=generation;overall.run_id=run_id;
    for(const auto& root:unique){
        Totals local;local.clock.start();local.generation=generation;local.run_id=run_id;
        local.root_identity=grants.value(root).toString();
        local.remaining=overall.remaining-overall.visited;
        local.milliseconds=qMax<qint64>(0,overall.milliseconds-overall.clock.elapsed());
        // Bound the whole request as well as each root.
        if(overall.visited>=overall.remaining||!overall.checkpoint()){overall.bounded=true;break;}
        const auto drive=root.left(3).toUpper();
        const auto identity=volume_key(drive);
        if(identity.isEmpty()||identity!=identity_volume(grants.value(root).toString()))return {};
        if(volume_roots.contains(identity)&&volume_roots.value(identity)!=drive)return {};
        volume_roots.insert(identity,drive);
        lock_ancestors(drive,root.split('/',Qt::SkipEmptyParts),1,local);
        if(local.revoked||local.identity_changed||volume_key(drive)!=identity||!quick_scan_authority::live(generation,run_id))return {};
        const auto previous=volumes.value(drive).toObject().value("volume_id").toString();
        if(!previous.isEmpty()&&previous!=identity)return {};
        overall.skipped+=local.skipped;overall.errors+=local.errors;overall.visited+=local.visited;
        overall.bounded=overall.bounded||local.bounded;
        auto volume=volumes.value(drive).toObject();
        auto types=volume.value("types").toArray();
        if(types.isEmpty())types=QJsonArray{QJsonObject{},QJsonObject{},QJsonObject{}};
        for(unsigned i=0;i<3;++i){
            if(overall.bytes[i]>static_cast<quint64>(std::numeric_limits<qint64>::max())-local.bytes[i])return {};
            overall.files[i]+=local.files[i];overall.bytes[i]+=local.bytes[i];
            const auto old=types[static_cast<int>(i)].toObject();
            types[static_cast<int>(i)]=QJsonObject{{"files",old.value("files").toInteger()+static_cast<qint64>(local.files[i])},
                {"bytes",old.value("bytes").toInteger()+static_cast<qint64>(local.bytes[i])}};
        }
        volumes.insert(drive,QJsonObject{{"types",types},{"volume_id",identity}});
        if(overall.bounded)break;
    }
    if(overall.revoked||!quick_scan_authority::live(generation,run_id))return {};
    auto result=overall.json();result.insert("volumes",volumes);result.insert("generation",generation);result.insert("run_id",run_id);return result;
}
inline bool self_test(const QString& root){
    if(!fixed_path(root))return false;
    Totals t;t.clock.start();
    enumerate(root,t,0);
    return !t.bounded&&t.errors==0&&t.files[0]==1&&t.bytes[0]==11&&
        t.files[1]==1&&t.bytes[1]==17&&t.files[2]==1&&t.bytes[2]==23&&t.skipped>=1;
}
#endif
inline int run(const QStringList& args){
#ifdef Q_OS_WIN
    QJsonObject report;
    if(args.size()==2&&args[1]=="--quick-scan-isolation-probe"){
        const auto encrypted=quick_scan_authority::protect(QByteArray("QuickScanIsolationProbe"),true);
        return quick_scan_process::launch(encrypted,true);
    }else if(args.size()==2&&args[1]=="--quick-scan-probe-worker"){
        if(!quick_scan_process::restricted_worker()||
            quick_scan_authority::protect(quick_scan_process::read_request(),false)!="QuickScanIsolationProbe")return 4;
        report={{"probe","restricted-job-and-dpapi"}};
    }else if(args.size()==2&&args[1]=="--storage-overview")report={{"devices",devices()}};
    else if(args.size()==2&&args[1]=="--quick-scan"){
        const auto request=quick_scan_process::read_request();
        // One scan per interactive session; no shared mutation or decoder job.
        quick_scan_process::Handle mutex(CreateMutexW(nullptr,TRUE,L"Local\\MediaIntelligence.QuickScan"));
        if(!mutex.h||GetLastError()==ERROR_ALREADY_EXISTS)return 4;
        return quick_scan_process::launch(request);
    }else if(args.size()==2&&args[1]=="--quick-scan-worker"){
        if(!quick_scan_process::restricted_worker())return 4;
        const auto request=QJsonDocument::fromJson(quick_scan_process::read_request()).object();
        if(!quick_scan_authority::authorized(request,quick_scan_authority::load()))return 2;
        if(!SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN))return 4;
        report=scan(request.value("roots").toObject().keys(),request);
        SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_END);
    }
    if(report.isEmpty())return 2;
    const auto bytes=QJsonDocument(report).toJson(QJsonDocument::Compact);
    return std::fwrite(bytes.constData(),1,static_cast<std::size_t>(bytes.size()),stdout)==static_cast<std::size_t>(bytes.size())?0:3;
#else
    Q_UNUSED(args);return 2;
#endif
}
}
