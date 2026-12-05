#pragma once
#include "quick_scan.hpp"
#include <QSet>
#include <QJsonObject>
#include <memory>
#include <optional>
#include <cstring>
#include <functional>
#include <algorithm>
#include <array>
#include <cstddef>
#ifdef Q_OS_WIN
#include <winioctl.h>
namespace dashboard_journal_qt {
struct Cursor{
    QString volume;
    quint64 id{},next{},first{};
    QJsonObject json()const{return {{"volume",volume},{"id",QString::number(id)},{"next",QString::number(next)}};}
};
inline quint64 file_reference(HANDLE handle){
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(handle,&info))return 0;
    return (static_cast<quint64>(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
}
// For filesystems or permissions without an accessible USN journal, arm a
// subtree change notification before reading the first directory. A signaled
// or failed notification cannot certify a coherent snapshot.
class ChangeGuard{
    HANDLE handle_{INVALID_HANDLE_VALUE};
public:
    explicit ChangeGuard(const QString& root){
        const auto path=quick_scan::extended(root).toStdWString();
        handle_=FindFirstChangeNotificationW(path.c_str(),TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_DIR_NAME|
            FILE_NOTIFY_CHANGE_ATTRIBUTES|FILE_NOTIFY_CHANGE_SIZE|
            FILE_NOTIFY_CHANGE_LAST_WRITE|FILE_NOTIFY_CHANGE_CREATION|
            FILE_NOTIFY_CHANGE_SECURITY);
    }
    ~ChangeGuard(){if(handle_!=INVALID_HANDLE_VALUE)FindCloseChangeNotification(handle_);}
    ChangeGuard(const ChangeGuard&)=delete;
    ChangeGuard& operator=(const ChangeGuard&)=delete;
    bool unchanged()const{return handle_!=INVALID_HANDLE_VALUE&&WaitForSingleObject(handle_,0)==WAIT_TIMEOUT;}
};
class Journal{
    std::unique_ptr<quick_scan::Handle> handle_;
    QString volume_;
public:
    explicit Journal(const QString& drive,const QString& volume):volume_(volume){
        if(drive.size()!=3||drive[1]!=':'||drive[2]!='/'||volume.isEmpty()||quick_scan::volume_key(drive)!=volume)return;
        wchar_t fs[32]{};
        const auto root=QDir::toNativeSeparators(drive).toStdWString();
        if(!GetVolumeInformationW(root.c_str(),nullptr,0,nullptr,nullptr,nullptr,fs,32)||QString::fromWCharArray(fs)!="NTFS")return;
        const auto path=(QStringLiteral("\\\\.\\")+drive.left(2)).toStdWString();
        auto h=std::make_unique<quick_scan::Handle>(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,0,nullptr));
        if(h->value!=INVALID_HANDLE_VALUE)handle_=std::move(h);
    }
    std::optional<Cursor> cursor()const{
        if(!handle_)return {};
        USN_JOURNAL_DATA_V0 info{};DWORD actual{};
        if(!DeviceIoControl(handle_->value,FSCTL_QUERY_USN_JOURNAL,nullptr,0,&info,sizeof(info),&actual,nullptr)||actual<sizeof(info)||
            !info.UsnJournalID||info.NextUsn<0||info.FirstUsn<0||info.LowestValidUsn<0)return {};
        const auto first=static_cast<quint64>(std::max(info.FirstUsn,info.LowestValidUsn)),next=static_cast<quint64>(info.NextUsn);
        if(first>next)return {};
        return Cursor{volume_,info.UsnJournalID,next,first};
    }
    // A bounded V2 NTFS journal reader. Unsupported records, wrap, loss of
    // access, budget exhaustion and journal replacement all require fallback.
    std::optional<QSet<quint64>> changes(const Cursor& start,const Cursor& end,const std::function<bool()>& live)const{
        if(!handle_||start.volume!=volume_||end.volume!=volume_||start.id!=end.id||start.next<end.first||start.next>end.next)return {};
        QSet<quint64> dirty;auto next=start.next;
        alignas(USN_RECORD_V2) std::array<std::byte,65536> bytes{};
        const auto load=[&](std::size_t at,auto& value){std::memcpy(&value,bytes.data()+at,sizeof(value));};
        for(unsigned calls=0;next<end.next&&calls<16384;++calls){
            if(!live())return {};
            READ_USN_JOURNAL_DATA_V0 request{};request.StartUsn=static_cast<USN>(next);request.ReasonMask=0xffffffffu;request.UsnJournalID=end.id;
            DWORD actual{};
            if(!DeviceIoControl(handle_->value,FSCTL_READ_USN_JOURNAL,&request,sizeof(request),bytes.data(),static_cast<DWORD>(bytes.size()),&actual,nullptr)||actual<sizeof(USN))return {};
            USN advanced{};load(0,advanced);
            if(advanced<0||static_cast<quint64>(advanced)<=next)return {};
            std::size_t at=sizeof(USN);
            while(at<actual){
                constexpr auto header=offsetof(USN_RECORD_V2,FileName);
                if(actual-at<header)return {};
                DWORD extent{};WORD major{},minor{};USN usn{};DWORDLONG file{},parent{};
                load(at+offsetof(USN_RECORD_V2,RecordLength),extent);load(at+offsetof(USN_RECORD_V2,MajorVersion),major);
                load(at+offsetof(USN_RECORD_V2,MinorVersion),minor);
                if(major!=2||minor!=0||extent<header||extent>actual-at)return {};
                load(at+offsetof(USN_RECORD_V2,Usn),usn);
                if(usn<0)return {};
                if(static_cast<quint64>(usn)<end.next){
                    load(at+offsetof(USN_RECORD_V2,FileReferenceNumber),file);
                    load(at+offsetof(USN_RECORD_V2,ParentFileReferenceNumber),parent);
                    if(!file||!parent||dirty.size()>2000000)return {};
                    dirty.insert(file);dirty.insert(parent);
                }
                at+=extent;
            }
            next=static_cast<quint64>(advanced);
        }
        if(next<end.next)return {};
        const auto after=cursor();if(!after||after->id!=end.id||after->first>end.next)return {};
        return dirty;
    }
};
inline std::optional<Cursor> previous(const QJsonObject& o,const Cursor& current){
    bool id_ok=false,next_ok=false;const auto id=o.value("id").toString().toULongLong(&id_ok),next=o.value("next").toString().toULongLong(&next_ok);
    if(!id_ok||!next_ok||o.value("volume").toString()!=current.volume||id!=current.id||next<current.first||next>current.next)return {};
    return Cursor{current.volume,id,next,current.first};
}
}
#endif
