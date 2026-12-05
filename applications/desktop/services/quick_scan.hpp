#pragma once
#include "quick_scan_authority.hpp"
#include "quick_scan_process.hpp"
#include "quick_scan_network.hpp"
#include "storage_profile_qt.hpp"
#include "home_inventory_qt.hpp"
#include "dashboard_scan_stream.hpp"
#include "directory_footprint.hpp"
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
#include <cstring>
#include "../../../interfaces/storage_engine/media_formats.hpp"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>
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
    return !root.isEmpty()&&approved.contains(root,Qt::CaseInsensitive);
}
// Strict application-side admission for issued metadata operations. One
// shared clock spans the whole scan; no per-root burst or accumulated credit.
struct IoAdmission{
    static constexpr qint64 interval_ns=4000000; // at most 250 admitted operations/s
    static constexpr quint64 max_operations=15000;
    static constexpr quint64 max_query_bytes=512ull*1024*1024;
    QElapsedTimer clock;
    qint64 next{};
    quint64 operations{},query_bytes{};
    bool admit(quint64 bytes){
        if(!clock.isValid())clock.start();
        if(operations>=max_operations||bytes>max_query_bytes-query_bytes||clock.elapsed()>=60000)return false;
        for(auto remaining=next-clock.nsecsElapsed();remaining>0;remaining=next-clock.nsecsElapsed())
            QThread::usleep(static_cast<unsigned long>((remaining+999)/1000));
        if(clock.elapsed()>=60000)return false;
        next=clock.nsecsElapsed()+interval_ns;
        ++operations;query_bytes+=bytes;
        return true;
    }
};
inline constexpr std::size_t size_band_count=6;
inline constexpr quint64 mib=1024ull*1024,gib=1024ull*mib;
inline constexpr std::array<quint64,size_band_count-1> size_limits{mib,10*mib,100*mib,gib,10*gib};
inline std::size_t size_band(quint64 size){
    std::size_t band=0;while(band<size_limits.size()&&size>=size_limits[band])++band;return band;
}
struct SizeDistribution{
    std::array<std::array<quint64,size_band_count>,3> counts{},sizes{};
    bool merge(const SizeDistribution& other){
        constexpr auto ceiling=static_cast<quint64>(std::numeric_limits<qint64>::max());
        for(std::size_t i=0;i<3;++i)for(std::size_t j=0;j<size_band_count;++j)
            if(counts[i][j]>ceiling-other.counts[i][j]||sizes[i][j]>ceiling-other.sizes[i][j])return false;
        for(std::size_t i=0;i<3;++i)for(std::size_t j=0;j<size_band_count;++j){
            counts[i][j]+=other.counts[i][j];sizes[i][j]+=other.sizes[i][j];
        }
        return true;
    }
    QJsonArray json()const{
        QJsonArray families;
        for(std::size_t i=0;i<3;++i){
            QJsonArray bands;
            for(std::size_t j=0;j<size_band_count;++j)
                bands.append(QJsonObject{{"files",static_cast<qint64>(counts[i][j])},{"bytes",static_cast<qint64>(sizes[i][j])}});
            families.append(bands);
        }
        return families;
    }
};
inline bool valid_size_distribution(const QJsonObject& report){
    const auto types=report.value("types").toArray(),families=report.value("size_distribution").toArray();
    if(types.size()!=3||families.size()!=3)return false;
    qint64 large_count=0,large_size=0;
    constexpr auto maximum=std::numeric_limits<qint64>::max();
    for(int i=0;i<3;++i){
        const auto bands=families[i].toArray();
        if(bands.size()!=static_cast<qsizetype>(size_band_count))return false;
        qint64 total_count=0,total_size=0;
        for(std::size_t j=0;j<size_band_count;++j){
            const auto row=bands[static_cast<qsizetype>(j)].toObject();
            const auto count=row.value("files").toInteger(-1),size=row.value("bytes").toInteger(-1);
            if(count<0||count>2000000||size<0||(!count&&size)||total_count>2000000-count||total_size>maximum-size)return false;
            const auto lower=j?size_limits[j-1]:0;
            const auto upper=j<size_limits.size()?size_limits[j]:0;
            if(count&&(static_cast<quint64>(size)/static_cast<quint64>(count)<lower||
                (upper&&(static_cast<quint64>(size)/static_cast<quint64>(count)>=upper))))return false;
            total_count+=count;total_size+=size;
            if(j>=4){
                if(large_count>maximum-count||large_size>maximum-size)return false;
                large_count+=count;large_size+=size;
            }
        }
        if(total_count!=types[i].toObject().value("files").toInteger(-1)||
            total_size!=types[i].toObject().value("bytes").toInteger(-1))return false;
    }
    return large_count==report.value("large_files").toInteger(-1)&&large_size==report.value("large_bytes").toInteger(-1);
}
// A published all-storage result must equal its individual volume records.
inline bool valid_volume_distributions(const QJsonObject& report){
    if(!valid_size_distribution(report)||!report.value("volumes").isObject())return false;
    const auto volumes=report.value("volumes").toObject();
    if(volumes.size()>quick_scan_authority::max_roots)return false;
    SizeDistribution combined;
    for(auto it=volumes.begin();it!=volumes.end();++it){
        const auto volume=it.value().toObject();
        if(!valid_size_distribution(volume))return false;
        const auto families=volume.value("size_distribution").toArray();
        SizeDistribution local;
        for(std::size_t family=0;family<3;++family){
            const auto bands=families[static_cast<qsizetype>(family)].toArray();
            for(std::size_t band=0;band<size_band_count;++band){
                const auto entry=bands[static_cast<qsizetype>(band)].toObject();
                local.counts[family][band]=static_cast<quint64>(entry.value("files").toInteger());
                local.sizes[family][band]=static_cast<quint64>(entry.value("bytes").toInteger());
            }
        }
        if(!combined.merge(local))return false;
    }
    return combined.json()==report.value("size_distribution").toArray();
}
struct Totals{
    std::array<quint64,3> files{},bytes{};
    SizeDistribution distribution;
    storage_profile_qt::Profile profile;
    home_inventory_qt::Inventory inventory;
    std::vector<quint64> folder_files;
    int folder_slot=-1;
    directory_footprint::Tree directories;
    QString directory_root;
    int directory_index=-1;
    quint64 reference_time{};
    quint64 skipped{},errors{},visited{},queries{},large_files{},large_bytes{};
    static constexpr quint64 large_threshold=1024ull*1024*1024;
    quint64 remaining{2000000};
    qint64 milliseconds{60000},last_check{},last_progress{};
    quint64 prior_visited{};
    QString generation,run_id,root_identity;
    bool revoked{},identity_changed{};
    bool bounded{},classifier_failed{};
#ifdef Q_OS_WIN
    const quick_scan_process::ClassifierPipe* classifier{};
    media::quick_scan_wire::Request pending{};
    std::array<quint64,media::quick_scan_wire::batch_limit> pending_sizes{},pending_modified{};
    std::array<int,media::quick_scan_wire::batch_limit> pending_directories{},pending_folders{};
    std::array<unsigned,media::quick_scan_wire::batch_limit> pending_depth{};
    std::array<qint64,media::quick_scan_wire::batch_limit> pending_allocations{};
    std::array<quint32,media::quick_scan_wire::batch_limit> pending_attributes{};
    std::array<bool,media::quick_scan_wire::batch_limit> pending_known{};
#endif
    QElapsedTimer clock;
    IoAdmission owned_io;
    IoAdmission* io=&owned_io;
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
        if(!generation.isEmpty()&&clock.elapsed()-last_progress>=1000){
            last_progress=clock.elapsed();
            std::fprintf(stderr,"MI_SCAN_PROGRESS %llu\n",static_cast<unsigned long long>(prior_visited+visited));std::fflush(stderr);
        }
        // Bound metadata traversal rate without changing system-wide I/O policy.
        if(visited%128==0){
            const auto target=static_cast<qint64>(visited/128)*5;
            if(target>clock.elapsed())QThread::msleep(static_cast<unsigned long>(qMin<qint64>(target-clock.elapsed(),5)));
        }
        return true;
    }
    bool query(quint64 requested_bytes=0){
        if(!checkpoint()||!io->admit(requested_bytes)){bounded=true;return false;}
        ++queries;return checkpoint();
    }
    void accumulate(unsigned family,quint64 size){
        if(!family||family>3)return;
        const auto i=family-1;
        if(size>static_cast<quint64>(std::numeric_limits<qint64>::max())||
            bytes[i]>static_cast<quint64>(std::numeric_limits<qint64>::max())-size){bounded=true;return;}
        if(size>=large_threshold&&large_bytes>static_cast<quint64>(std::numeric_limits<qint64>::max())-size){bounded=true;return;}
        const auto band=size_band(size);
        ++files[i];bytes[i]+=size;
        ++distribution.counts[i][band];distribution.sizes[i][band]+=size;
        if(size>=large_threshold){++large_files;large_bytes+=size;}
    }
    bool record_media(unsigned family,quint64 size,const std::u8string_view extension,quint64 modified,int directory,int folder,unsigned depth,qint64 allocation,quint32 attributes,bool known){
        if(!family)return true;
        const auto* entry=media::find_format(extension);
        if(!entry||family>3||storage_profile_qt::family(*entry)!=family){classifier_failed=true;bounded=true;return false;}
        const auto before=files[family-1];accumulate(family,size);
        if(files[family-1]==before)return false;
        if(!profile.add(static_cast<std::size_t>(entry-media::media_formats.data()),family-1,size,modified,reference_time)||!directories.add(directory,family-1,size)){
            classifier_failed=true;bounded=true;return false;
        }
        if(reference_time&&!inventory.add(depth,size,modified,reference_time,allocation,attributes,known,family)){classifier_failed=true;bounded=true;return false;}
        if(folder>=0&&static_cast<std::size_t>(folder)<folder_files.size())++folder_files[static_cast<std::size_t>(folder)];
        return true;
    }
    QJsonObject inventory_json()const{auto result=inventory;result.reference_day=reference_time/home_inventory_qt::day_ticks;for(const auto count:folder_files)result.folder(count);return home_inventory_qt::json(result);}
    bool flush(){
#ifdef Q_OS_WIN
        if(!classifier||!pending.count)return !classifier_failed;
        media::quick_scan_wire::Response reply{};
        if(!classifier->exchange(pending,reply)){classifier_failed=true;bounded=true;return false;}
        for(std::uint32_t i=0;i<pending.count;++i){
            if(reply.family[i]>3){classifier_failed=true;bounded=true;return false;}
            const auto& ext=pending.extensions[i];
            std::size_t length=0;while(length<ext.size()&&ext[length])++length;
            if(!record_media(reply.family[i],pending_sizes[i],std::u8string_view(reinterpret_cast<const char8_t*>(ext.data()),length),pending_modified[i],pending_directories[i],pending_folders[i],pending_depth[i],pending_allocations[i],pending_attributes[i],pending_known[i]))return false;
        }
        pending={};
#endif
        return !classifier_failed;
    }
    void add(const QString& name,quint64 size,quint64 modified=0,unsigned depth=0,qint64 allocation=-1,quint32 attributes=0,bool known=false){
        const auto dot=name.lastIndexOf('.');
        if(dot<0)return;
        const auto utf8=name.mid(dot).toLower().toUtf8();
#ifdef Q_OS_WIN
        if(classifier){
            if(utf8.size()>=static_cast<qsizetype>(media::quick_scan_wire::extension_limit)||utf8.contains('\0'))return;
            // Skip unregistered suffixes before IPC. Every registered media
            // suffix still goes through the isolated classifier and validator.
            if(!media::find_format(std::u8string_view(reinterpret_cast<const char8_t*>(utf8.constData()),static_cast<std::size_t>(utf8.size()))))return;
            pending.signature=media::quick_scan_wire::magic;
            const auto index=pending.count++;
            std::memcpy(pending.extensions[index].data(),utf8.constData(),static_cast<std::size_t>(utf8.size()));
            pending_sizes[index]=size;pending_modified[index]=modified;pending_directories[index]=directory_index;
            pending_folders[index]=folder_slot;pending_depth[index]=depth;pending_allocations[index]=allocation;pending_attributes[index]=attributes;pending_known[index]=known;
            if(pending.count==media::quick_scan_wire::batch_limit)flush();
            return;
        }
#endif
        // In-process classification is used only by the synthetic self-test,
        // never by a real authorized scan request.
        const auto* f=media::find_format(std::u8string_view(reinterpret_cast<const char8_t*>(utf8.constData()),static_cast<std::size_t>(utf8.size())));
        if(f)record_media(storage_profile_qt::family(*f),size,std::u8string_view(reinterpret_cast<const char8_t*>(utf8.constData()),static_cast<std::size_t>(utf8.size())),modified,directory_index,folder_slot,depth,allocation,attributes,known);
    }
    QJsonObject json()const{
        QJsonArray types;
        for(unsigned i=0;i<3;++i)types.append(QJsonObject{{"files",static_cast<qint64>(files[i])},{"bytes",static_cast<qint64>(bytes[i])}});
        return {{"types",types},{"skipped",static_cast<qint64>(skipped)},{"errors",static_cast<qint64>(errors)},
            {"complete",!bounded&&errors==0},{"limited",bounded},{"visited",static_cast<qint64>(visited)},{"elapsed_ms",clock.isValid()?clock.elapsed():0},
            {"large_files",static_cast<qint64>(large_files)},{"large_bytes",static_cast<qint64>(large_bytes)},{"size_distribution",distribution.json()},{"metadata_profile",storage_profile_qt::json(profile)}};
    }
};
#ifdef Q_OS_WIN
// No file contents are opened. Every descendant is opened relative to a
// previously validated directory handle, not by resolving a concatenated path.
// Shared read/write/delete permits concurrent normal filesystem operations.
inline constexpr DWORD directory_sharing=FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE;
struct Handle{
    HANDLE value{INVALID_HANDLE_VALUE};
    explicit Handle(HANDLE v):value(v){}
    ~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
};
inline constexpr DWORD excluded=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_HIDDEN|
    FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_OFFLINE|0x00040000u|0x00400000u;
inline bool safe_directory(HANDLE h,bool volume_root=false){
    BY_HANDLE_FILE_INFORMATION info{};
    const DWORD prohibited=volume_root?excluded&~(FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_SYSTEM):excluded;
    return h!=INVALID_HANDLE_VALUE&&GetFileInformationByHandle(h,&info)&&
        (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(info.dwFileAttributes&prohibited);
}
inline bool component_name(const QString& name){
    return !name.isEmpty()&&name!="."&&name!=".."&&!name.contains('/')&&!name.contains('\\')&&
        !name.contains(':')&&!name.contains(QChar(0))&&name.size()<=255;
}
inline HANDLE relative_directory(HANDLE parent,const QString& name,ACCESS_MASK access){
    if(parent==INVALID_HANDLE_VALUE||!component_name(name))return INVALID_HANDLE_VALUE;
    using Open=NTSTATUS (NTAPI*)(PHANDLE,ACCESS_MASK,POBJECT_ATTRIBUTES,PIO_STATUS_BLOCK,
        PLARGE_INTEGER,ULONG,ULONG,ULONG,ULONG,PVOID,ULONG);
    static const auto open=[]{
        const auto address=GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtCreateFile");
        Open function{};static_assert(sizeof(function)==sizeof(address));
        std::memcpy(&function,&address,sizeof(function));return function;
    }();
    if(!open)return INVALID_HANDLE_VALUE;
    auto wide=name.toStdWString();
    UNICODE_STRING unicode{};
    unicode.Length=static_cast<USHORT>(wide.size()*sizeof(wchar_t));
    unicode.MaximumLength=unicode.Length;unicode.Buffer=wide.data();
    OBJECT_ATTRIBUTES object{};
    object.Length=static_cast<ULONG>(sizeof(object));object.RootDirectory=parent;object.ObjectName=&unicode;
    // OBJ_DONT_REPARSE + OBJ_CASE_INSENSITIVE. Reject reparse traversal even
    // if the entry changes between enumeration and this single-component open.
    object.Attributes=0x00001000u|0x00000040u;
    IO_STATUS_BLOCK status{};
    HANDLE handle=INVALID_HANDLE_VALUE;
    constexpr ULONG open_existing=1u,directory_file=1u,synchronous=0x20u,open_reparse=0x00200000u;
    const auto result=open(&handle,access|SYNCHRONIZE,&object,&status,nullptr,0,directory_sharing,
        open_existing,directory_file|synchronous|open_reparse,nullptr,0);
    return result>=0?handle:INVALID_HANDLE_VALUE;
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
    if(!safe_directory(handle,path.size()==3)||!same_path(handle,path)||!GetFileInformationByHandle(handle,&info))return {};
    const auto volume=volume_key(path.left(3).toUpper());
    if(volume.isEmpty())return {};
    const auto index=(static_cast<quint64>(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
    if(!index&&path.size()!=3)return {};
    return volume+"|"+QString::number(static_cast<quint32>(info.dwVolumeSerialNumber),16)+"|"+QString::number(index,16);
}
inline QString identity_volume(const QString& identity){return identity.section('|',0,0);}
inline bool excluded_name(const QString& name){
    static const QStringList names{"Windows","Program Files","Program Files (x86)","ProgramData",
        "System Volume Information","$Recycle.Bin","AppData"};
    return names.contains(name,Qt::CaseInsensitive);
}
inline void enumerate_handle(HANDLE handle,const QString& path,Totals& totals,unsigned depth){
    if(depth>128){++totals.errors;return;}
    if(!totals.query())return;
    if(!safe_directory(handle,path.size()==3)||!same_path(handle,path)){++totals.errors;totals.identity_changed=true;return;}
    if(depth==0&&!totals.root_identity.isEmpty()&&directory_identity(handle,path)!=totals.root_identity){
        totals.identity_changed=true;totals.bounded=true;return;
    }
    const auto prior_folder=totals.folder_slot;
    totals.folder_slot=static_cast<int>(totals.folder_files.size());totals.folder_files.push_back(0);
    struct RestoreFolder{Totals& totals;int prior;~RestoreFolder(){totals.folder_slot=prior;}} restore_folder{totals,prior_folder};
    const auto prior_directory=totals.directory_index;
    if(!totals.directory_root.isEmpty()){
        const auto relative=depth==0?QString():path.mid(totals.directory_root.size()+(totals.directory_root.endsWith('/')?0:1));
        totals.directory_index=depth==0?0:totals.directories.enter(relative,prior_directory);
        if(totals.directory_index<0){totals.bounded=true;return;}
    }
    struct RestoreDirectory{Totals& totals;int prior;~RestoreDirectory(){totals.directory_index=prior;}} restore{totals,prior_directory};
    // Enumerate through the validated directory handle rather than a wildcard
    // path. This avoids a second path traversal and never opens file contents.
    std::vector<std::uint64_t> buffer(8192);
    const auto extent=buffer.size()*sizeof(std::uint64_t);
    for(;;){
        if(!totals.query(static_cast<quint64>(extent)))return;
        if(!safe_directory(handle,path.size()==3)||!same_path(handle,path)){totals.identity_changed=true;return;}
        if(!GetFileInformationByHandleEx(handle,FileIdBothDirectoryInfo,buffer.data(),static_cast<DWORD>(extent))){
            const auto error=GetLastError();
            if(error!=ERROR_NO_MORE_FILES)++totals.errors;
            if(!same_path(handle,path)||!safe_directory(handle,path.size()==3))totals.identity_changed=true;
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
                else if(entry->FileAttributes&FILE_ATTRIBUTE_DIRECTORY){
                    if(!totals.query())return;
                    const Handle child(relative_directory(handle,name,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES));
                    BY_HANDLE_FILE_INFORMATION info{};
                    if(child.value==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(child.value,&info)||
                        !safe_directory(child.value)){++totals.skipped;++totals.errors;}
                    else{
                        const auto id=(static_cast<quint64>(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
                        if(entry->FileId.QuadPart&&id!=static_cast<quint64>(entry->FileId.QuadPart)){
                            ++totals.errors;totals.identity_changed=true;return;
                        }
                        enumerate_handle(child.value,path+(path.endsWith('/')?QString():QString("/"))+name,totals,depth+1);
                    }
                }
                else if(entry->EndOfFile.QuadPart<0){++totals.errors;}
                else totals.add(name,static_cast<quint64>(entry->EndOfFile.QuadPart),entry->LastWriteTime.QuadPart>0?static_cast<quint64>(entry->LastWriteTime.QuadPart):0,depth,entry->AllocationSize.QuadPart,entry->FileAttributes,true);
                if(totals.bounded||totals.identity_changed)return;
            }
            if(!entry->NextEntryOffset)break;
            if(entry->NextEntryOffset<header||entry->NextEntryOffset%alignof(FILE_ID_BOTH_DIR_INFO)||
                entry->NextEntryOffset>extent-offset-header){++totals.errors;return;}
            offset+=entry->NextEntryOffset;
        }
    }
}
inline void enumerate(const QString& path,Totals& totals,unsigned depth){
    if(!totals.query())return;
    const Handle directory(CreateFileW(extended(path).toStdWString().c_str(),
        FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,directory_sharing,nullptr,OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(directory.value==INVALID_HANDLE_VALUE){++totals.errors;return;}
    enumerate_handle(directory.value,path,totals,depth);
}
inline bool ancestor_safe(HANDLE handle,const QString& path,qsizetype index){
    BY_HANDLE_FILE_INFORMATION info{};
    return handle!=INVALID_HANDLE_VALUE&&GetFileInformationByHandle(handle,&info)&&
        (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)&&
        same_path(handle,path)&&(index==1||!(info.dwFileAttributes&excluded));
}
inline void walk_ancestors(HANDLE parent,const QString& path,const QStringList& parts,qsizetype index,Totals& totals){
    if(!totals.query()||!ancestor_safe(parent,path,index)){++totals.errors;return;}
    if(index==parts.size()){enumerate_handle(parent,path,totals,0);return;}
    const auto name=parts[index];
    if(excluded_name(name)||!component_name(name)){++totals.errors;return;}
    const ACCESS_MASK access=index+1==parts.size()?FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES:FILE_READ_ATTRIBUTES|FILE_TRAVERSE;
    if(!totals.query())return;
    const Handle child(relative_directory(parent,name,access));
    walk_ancestors(child.value,path+(path.endsWith('/')?QString():QString("/"))+name,parts,index+1,totals);
    if(!ancestor_safe(parent,path,index))totals.identity_changed=true;
}
inline void lock_ancestors(const QString& path,const QStringList& parts,qsizetype index,Totals& totals){
    if(!totals.query())return;
    const ACCESS_MASK access=parts.size()==index?FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES:FILE_READ_ATTRIBUTES|FILE_TRAVERSE;
    const Handle volume(CreateFileW(extended(path).toStdWString().c_str(),access,
        directory_sharing,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    walk_ancestors(volume.value,path,parts,index,totals);
}
inline QString identity_walk(HANDLE parent,const QString& path,const QStringList& parts,qsizetype index){
    if(!ancestor_safe(parent,path,index))return {};
    if(index==parts.size())return directory_identity(parent,path);
    const auto name=parts[index];
    if(excluded_name(name)||!component_name(name))return {};
    const Handle child(relative_directory(parent,name,FILE_READ_ATTRIBUTES|FILE_TRAVERSE));
    const auto result=identity_walk(child.value,path+(path.endsWith('/')?QString():QString("/"))+name,parts,index+1);
    return ancestor_safe(parent,path,index)?result:QString{};
}
inline QString root_identity_at(const QString& path,const QStringList& parts,qsizetype index){
    const Handle volume(CreateFileW(extended(path).toStdWString().c_str(),FILE_READ_ATTRIBUTES|FILE_TRAVERSE,
        directory_sharing,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    return identity_walk(volume.value,path,parts,index);
}
inline bool fixed_path(const QString& path){
    if(path.size()<3||path.size()>1024||!path[0].isLetter()||path[1]!=':'||path[2]!='/'||
        path!=QDir::cleanPath(path)||path.mid(2).contains(':')||path.contains('\\')||path.contains(QChar(0)))return false;
    const auto root=path.left(3).toUpper();
    const auto native=QDir::toNativeSeparators(root).toStdWString();
    const auto kind=GetDriveTypeW(native.c_str());
    if(kind!=DRIVE_FIXED&&kind!=DRIVE_REMOVABLE)return false;
    if(volume_key(root).isEmpty())return false;
    wchar_t target[1024]{};
    if(!QueryDosDeviceW(native.substr(0,2).c_str(),target,1024))return false;
    // Reject mapped network drives, SUBST aliases and cloud redirectors.
    const auto device=QString::fromWCharArray(target);
    if(!device.startsWith(QStringLiteral("\\Device\\HarddiskVolume"),Qt::CaseInsensitive))return false;
    wchar_t fs[32]{};
    if(!GetVolumeInformationW(native.c_str(),nullptr,0,nullptr,nullptr,nullptr,fs,32))return false;
    const QString format=QString::fromWCharArray(fs);
    if(format.compare("NTFS",Qt::CaseInsensitive)&&format.compare("exFAT",Qt::CaseInsensitive)&&
        format.compare("FAT32",Qt::CaseInsensitive))return false;
    wchar_t windows[32768]{};
    const auto length=GetWindowsDirectoryW(windows,32768);
    if(!length||length>=32768)return false;
    const auto system_drive=QString::fromWCharArray(windows,static_cast<int>(length)).left(2);
    // System-volume root is never offered: scan selected user folders instead.
    if(path.size()==3&&root.left(2).compare(system_drive,Qt::CaseInsensitive)==0)return false;
    for(const auto& part:path.mid(3).split('/',Qt::SkipEmptyParts))
        if(!component_name(part)||excluded_name(part)||part.endsWith('.')||part.endsWith(' '))return false;
    return true;
}
inline bool contains_path(const QString& parent,const QString& child){
    return parent.compare(child,Qt::CaseInsensitive)==0||
        child.startsWith(parent+(parent.endsWith('/')?QString():QString("/")),Qt::CaseInsensitive);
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
inline QJsonObject scan(const QStringList& roots,const QJsonObject& request={},
    const quick_scan_process::ClassifierPipe* classifier=nullptr){
    if(!classifier||!classifier->valid())return {};
    const auto generation=request.value("generation").toString();
    const auto run_id=request.value("run_id").toString();
    const auto grants=request.value("roots").toObject();
    if(!quick_scan_authority::authorized(request,quick_scan_authority::load())||!quick_scan_authority::live(generation,run_id))return {};
    if(roots.isEmpty()||roots.size()>quick_scan_authority::max_roots)return {};
    QStringList unique;
    for(const auto& root:roots){
        if(!allowed(root,grants.keys())||!fixed_path(root)||grants.value(root).toString()!=root_identity(root))return {};
        for(const auto& prior:unique)
            if(contains_path(prior,root)||contains_path(root,prior))return {};
        unique<<root;
    }
    QJsonObject volumes,root_footprint;
    QHash<QString,QString> volume_roots;
    QHash<QString,SizeDistribution> volume_distributions;
    QHash<QString,storage_profile_qt::Profile> volume_profiles;
    Totals overall;overall.clock.start();overall.generation=generation;overall.run_id=run_id;
    FILETIME reference{};GetSystemTimeAsFileTime(&reference);
    overall.reference_time=(static_cast<quint64>(reference.dwHighDateTime)<<32)|reference.dwLowDateTime;
    qsizetype roots_remaining=unique.size();
    QStringList processed_roots;
    for(const auto& root:unique){
        Totals local;local.clock.start();local.generation=generation;local.run_id=run_id;local.directory_root=root;
        local.root_identity=grants.value(root).toString();local.io=overall.io;local.classifier=classifier;local.reference_time=overall.reference_time;
        local.prior_visited=overall.visited;
        local.remaining=(overall.remaining-overall.visited)/static_cast<quint64>(roots_remaining);
        local.milliseconds=qMax<qint64>(0,overall.milliseconds-overall.clock.elapsed())/roots_remaining;
        --roots_remaining;
        // Split the remaining global budget across roots so one disk cannot starve all others.
        if(overall.visited>=overall.remaining||overall.clock.elapsed()>=overall.milliseconds){overall.bounded=true;break;}
        if(!quick_scan_authority::live(generation,run_id))return {};
        const auto drive=root.left(3).toUpper();
        const auto identity=volume_key(drive);
        if(identity.isEmpty()||identity!=identity_volume(grants.value(root).toString()))return {};
        if(volume_roots.contains(identity)&&volume_roots.value(identity)!=drive)return {};
        volume_roots.insert(identity,drive);
        lock_ancestors(drive,root.split('/',Qt::SkipEmptyParts),1,local);
        if(!local.flush()||local.revoked||local.identity_changed||volume_key(drive)!=identity||!quick_scan_authority::live(generation,run_id))return {};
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
        if(overall.large_bytes>static_cast<quint64>(std::numeric_limits<qint64>::max())-local.large_bytes)return {};
        overall.large_files+=local.large_files;overall.large_bytes+=local.large_bytes;
        const auto prior_large=volume.value("large_bytes").toInteger();
        if(prior_large<0||static_cast<quint64>(prior_large)>static_cast<quint64>(std::numeric_limits<qint64>::max())-local.large_bytes)return {};
        auto& volume_distribution=volume_distributions[drive];
        if(!overall.distribution.merge(local.distribution)||!volume_distribution.merge(local.distribution))return {};
        auto local_roots=volume.value("root_footprint").toObject();
        const QJsonObject root_record{{"types",local.json().value("types")},{"complete",local.errors==0&&!local.bounded},{"directories",local.directories.json()},{"inventory",local.inventory_json()}};
        directory_footprint::Tree checked;home_inventory_qt::Inventory inventory_checked;
        if(!directory_footprint::parse(root_record,checked)||!home_inventory_qt::parse(root_record,inventory_checked))return {};
        local_roots.insert(root,root_record);root_footprint.insert(root,root_record);
        auto& volume_profile=volume_profiles[drive];
        if(!overall.profile.merge(local.profile)||!volume_profile.merge(local.profile))return {};
        volumes.insert(drive,QJsonObject{{"types",types},{"volume_id",identity},{"size_distribution",volume_distribution.json()},
            {"metadata_profile",storage_profile_qt::json(volume_profile)},{"root_footprint",local_roots},
            {"skipped",volume.value("skipped").toInteger()+static_cast<qint64>(local.skipped)},
            {"errors",volume.value("errors").toInteger()+static_cast<qint64>(local.errors)},
            {"visited",volume.value("visited").toInteger()+static_cast<qint64>(local.visited)},{"elapsed_ms",volume.value("elapsed_ms").toInteger()+local.clock.elapsed()},
            {"large_files",volume.value("large_files").toInteger()+static_cast<qint64>(local.large_files)},
            {"large_bytes",prior_large+static_cast<qint64>(local.large_bytes)},
            {"complete",local.errors==0&&!local.bounded&&(volume.isEmpty()||volume.value("complete").toBool())}});
        processed_roots<<root;
        if(!quick_scan_authority::live(generation,run_id))return {};
        auto provisional=overall.json();auto provisional_volumes=volumes;
        for(auto it=provisional_volumes.begin();it!=provisional_volumes.end();++it){
            auto row=it.value().toObject();row["complete"]=false;it.value()=row;
        }
        provisional["complete"]=false;provisional["volumes"]=provisional_volumes;
        provisional["generation"]=generation;provisional["run_id"]=run_id;provisional["root_footprint"]=root_footprint;
        provisional["metadata_operations"]=static_cast<qint64>(overall.io->operations);
        provisional["directory_query_bytes"]=static_cast<qint64>(overall.io->query_bytes);
        if(!valid_volume_distributions(provisional)||!storage_profile_qt::valid_volumes(provisional)||!storage_profile_qt::valid_footprints(provisional,processed_roots))return {};
        const auto frame=QByteArray("MI_SCAN_SNAPSHOT ")+QJsonDocument(provisional).toJson(QJsonDocument::Compact)+"\n";
        if(frame.size()<=static_cast<qsizetype>(dashboard_scan_stream::max_payload+dashboard_scan_stream::snapshot_prefix.size()+1)&&std::fwrite(frame.constData(),1,static_cast<std::size_t>(frame.size()),stderr)!=static_cast<std::size_t>(frame.size()))return {};
        if(std::fflush(stderr)!=0)return {};
        if(overall.visited>=overall.remaining||overall.clock.elapsed()>=overall.milliseconds){overall.bounded=true;break;}
    }
    if(overall.revoked||!quick_scan_authority::live(generation,run_id)||!classifier->finish())return {};
    // A shared budget may stop before later approved roots on the same volume.
    // Conservatively mark all returned volume results partial in that case.
    for(const auto& root:unique)if(!processed_roots.contains(root)){
        const auto drive=root.left(3).toUpper();
        if(volumes.contains(drive)){auto record=volumes.value(drive).toObject();record["complete"]=false;volumes.insert(drive,record);}
    }
    auto result=overall.json();result.insert("volumes",volumes);result.insert("generation",generation);result.insert("run_id",run_id);
    result.insert("root_footprint",root_footprint);
    result.insert("metadata_operations",static_cast<qint64>(overall.io->operations));
    result.insert("directory_query_bytes",static_cast<qint64>(overall.io->query_bytes));
    if(!valid_volume_distributions(result)||!storage_profile_qt::valid_volumes(result)||!storage_profile_qt::valid_footprints(result,unique))return {};
    return result;
}
inline bool self_test(const QString& root){
    if(!fixed_path(root))return false;
    Totals t;t.clock.start();
    enumerate(root,t,0);
    return !t.bounded&&!t.identity_changed&&t.errors==0&&t.files[0]==1&&t.bytes[0]==11&&
        t.files[1]==1&&t.bytes[1]==17&&t.files[2]==1&&t.bytes[2]==23&&t.skipped>=1;
}
#endif
inline int run(const QStringList& args){
#ifdef Q_OS_WIN
    QJsonObject report;
    if(args.size()==2&&args[1]=="--quick-scan-isolation-probe"){
        quick_scan_process::Handle mutex(CreateMutexW(nullptr,TRUE,L"Local\\MediaIntelligence.QuickScan"));
        if(!mutex.h||GetLastError()==ERROR_ALREADY_EXISTS){quick_scan_process::fail("scan session mutex");return 4;}
        const auto encrypted=quick_scan_authority::protect(QByteArray("QuickScanIsolationProbe"),true);
        return quick_scan_process::launch(encrypted,true);
    }else if(args.size()==4&&args[1]=="--quick-scan-probe-worker"){
        if(!quick_scan_process::restricted_worker()){quick_scan_process::fail("broker restricted token or job validation");return 4;}
        if(quick_scan_authority::protect(quick_scan_process::read_request(),false)!="QuickScanIsolationProbe"){
            quick_scan_process::fail("broker DPAPI or request pipe");return 4;
        }
        const auto classifier=quick_scan_process::classifier_from_args(args);
        media::quick_scan_wire::Request request{};request.signature=media::quick_scan_wire::magic;request.count=4;
        std::memcpy(request.extensions[0].data(),".png",4);std::memcpy(request.extensions[1].data(),".mp4",4);
        std::memcpy(request.extensions[2].data(),".mp3",4);std::memcpy(request.extensions[3].data(),".txt",4);
        media::quick_scan_wire::Response reply{};
        if(!classifier.exchange(request,reply)){quick_scan_process::fail("classifier initial protocol exchange");return 4;}
        if(reply.family[0]!=1||reply.family[1]!=2||reply.family[2]!=3||reply.family[3]!=0){quick_scan_process::fail("classifier initial format mismatch",ERROR_INVALID_DATA);return 4;}
        request={};request.signature=media::quick_scan_wire::magic;
        std::array<std::uint8_t,media::quick_scan_wire::batch_limit> expected{};
        const auto verify_batch=[&]{
            if(!request.count)return true;
            if(!classifier.exchange(request,reply))return quick_scan_process::fail("classifier registry exchange");
            for(std::uint32_t i=0;i<request.count;++i)if(reply.family[i]!=expected[i])return quick_scan_process::fail("classifier registry mismatch",ERROR_INVALID_DATA);
            request={};request.signature=media::quick_scan_wire::magic;return true;
        };
        for(const auto& format:media::media_formats){
            if(format.extension.size()>=media::quick_scan_wire::extension_limit)return 4;
            const auto i=request.count++;
            std::memcpy(request.extensions[i].data(),format.extension.data(),format.extension.size());
            expected[i]=format.family==media::FormatFamily::image?1u:format.family==media::FormatFamily::video?2u:3u;
            if(request.count==media::quick_scan_wire::batch_limit&&!verify_batch())return 4;
        }
        if(!verify_batch())return 4;
        DWORD ipv4{},ipv6{};
        const bool network_verified=quick_scan_network::verify_loopback([&](const quick_scan_network::Ports& ports){
            request={};request.signature=media::quick_scan_wire::magic;request.count=media::quick_scan_wire::batch_limit+1;
            std::memcpy(request.extensions[0].data(),ports.data(),sizeof(ports));
            if(!classifier.exchange(request,reply))return quick_scan_process::fail("network probe exchange");
            std::memcpy(&ipv4,reply.family.data()+4,sizeof(ipv4));
            std::memcpy(&ipv6,reply.family.data()+8,sizeof(ipv6));
            if(reply.family[0]!=1){
                quick_scan_process::fail("IPv4 loopback probe",ipv4);
                return quick_scan_process::fail("IPv6 loopback probe",ipv6);
            }
            const auto denied=[](DWORD code){return code==10013u||code==10061u||code==10060u;};
            return (denied(ipv4)&&denied(ipv6))||quick_scan_process::fail("network denial evidence invalid",ERROR_INVALID_DATA);
        });
        if(!network_verified){quick_scan_process::fail("live loopback isolation qualification",ERROR_ACCESS_DENIED);return 4;}
        if(!classifier.finish()){quick_scan_process::fail("classifier shutdown exchange");return 4;}
        report={{"probe","restricted-job-and-dpapi"},{"network_isolated",true},{"classifier_verified",true},
            {"live_loopback_control",true},{"ipv4_denial_code",static_cast<qint64>(ipv4)},{"ipv6_denial_code",static_cast<qint64>(ipv6)}};
    }else if(args.size()==2&&args[1]=="--storage-overview")report={{"devices",devices()}};
    else if(args.size()==2&&args[1]=="--quick-scan"){
        const auto request=quick_scan_process::read_request();
        // One scan per interactive session; no shared mutation or decoder job.
        quick_scan_process::Handle mutex(CreateMutexW(nullptr,TRUE,L"Local\\MediaIntelligence.QuickScan"));
        if(!mutex.h||GetLastError()==ERROR_ALREADY_EXISTS){quick_scan_process::fail("scan session mutex");return 4;}
        return quick_scan_process::launch(request);
    }else if(args.size()==4&&args[1]=="--quick-scan-worker"){
        if(!quick_scan_process::restricted_worker())return 4;
        const auto request=QJsonDocument::fromJson(quick_scan_process::read_request()).object();
        if(!quick_scan_authority::authorized(request,quick_scan_authority::load()))return 2;
        if(!SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN))return 4;
        const auto classifier=quick_scan_process::classifier_from_args(args);
        report=scan(request.value("roots").toObject().keys(),request,&classifier);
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
