#pragma once
#include "quick_scan.hpp"
#include "library_preview_runtime.hpp"
#include "dashboard_image_evidence.hpp"
#include "dashboard_mos_qt.hpp"
#include "dashboard_journal_qt.hpp"
#include <QtWidgets>
#include <QtSql>
#include <QCryptographicHash>
#include <QPointer>
#include <QElapsedTimer>
#include <QThread>
#include <QLockFile>
#include <QStandardPaths>
#include <QProcess>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QUuid>
#include <limits>
#include <cstring>
#include <stdexcept>
#include <atomic>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
#ifdef Q_OS_WIN
#include <winioctl.h>
#endif

namespace dashboard_evidence_qt {
using Count=quint64;
struct Summary{
    Count discovered{},hashed{},decoded{},reused{},unavailable{},exact_groups{},duplicate_members{},cross_volume_groups{};
    Count allocation_candidates{},allocation_unknown{},similarity_edges{},similarity_clusters{};
    QMap<QString,QMap<QString,Count>> distributions;
    QMap<QString,storage_profile::Count> folders;
    QMap<QString,QString> parents;
    Count outlier_files{},outlier_bytes{};
    void add(const QString& dimension,const QString& value,Count count=1){
        auto& cell=distributions[dimension][value];if(count<=std::numeric_limits<Count>::max()-cell)cell+=count;
    }
};
struct State{
    Summary overall;QMap<QString,Summary> volumes;
    QString stage,error;bool running{},inventory_complete{},analysis_complete{},similarity_complete{},index_published{};
    QStringList scanned_drives;
    Count hash_reused{},pairs_filtered{},directories_reused{},directories_enumerated{};
    Count excluded{},errors{},added{},changed{},unchanged{},removed{},pairs_total{},pairs_checked{},pairs_unavailable{};
};
inline QString count_text(Count n){return QLocale().toString(static_cast<qulonglong>(n));}
inline QString bytes_text(Count n){
    double v=static_cast<double>(n);const QStringList units{"B","KiB","MiB","GiB","TiB","PiB"};qsizetype i=0;
    while(v>=1024&&i<units.size()-1){v/=1024;++i;}return QString::number(v,'f',i?1:0)+" "+units[i];
}
inline QByteArray hash_bytes(const QByteArray& bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
inline bool valid_sha(const QString& s){
    if(s.size()!=64)return false;for(auto c:s)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;return true;
}
inline QString bounded_text(const QJsonValue& v){
    if(!v.isString())return {};const auto s=v.toString();if(s.size()>80)return {};
    for(auto c:s)if(c.unicode()<32)return {};return s;
}
inline QString positive(const QJsonValue& value,qint64 maximum){
    const auto n=value.toInteger(-1);return n>0&&n<=maximum?QString::number(n):QString();
}
inline bool fraction(const QJsonValue& value,double& out){
    if(!value.isDouble())return false;out=value.toDouble();return std::isfinite(out)&&out>=0&&out<=1;
}
inline QString band(double seconds){
    if(!std::isfinite(seconds)||seconds<0)return "Unknown";
    return seconds<10?"<10 s":seconds<60?"10–60 s":seconds<300?"1–5 min":seconds<1800?"5–30 min":seconds<7200?"30–120 min":"2 h+";
}
inline QString diagnostic(const QJsonValue& value){
    double v{};if(!fraction(value,v))return "Unknown";
    return v==0?"0":v<.01?"0–1%":v<.05?"1–5%":v<.2?"5–20%":"20%+";
}
inline QString tag_status(const QJsonValue& value){
    const auto n=value.toInt(-1);return n==1?"Present":n==2?"Absent in inspected dictionaries":"Unknown";
}
// Keep only bounded, authenticated evidence. A successful report is not a
// checksum guarantee for every ancillary stream or the entire container.
inline QJsonObject facts(const QJsonObject& raw,const QString& digest,unsigned family){
    if(!valid_sha(digest)||raw.value("source_sha256").toString()!=digest||
        !raw.value("review_only").toBool()||!raw.value("mutation_authorized").isBool()||raw.value("mutation_authorized").toBool()||
        !raw.value("complete").isBool())return {};
    QJsonObject result{{"sha",digest},{"complete",raw.value("complete")},{"scope",bounded_text(raw.value("quality_scope"))}};
    const auto scope=result.value("scope").toString();
    if(family==2)result["scope"]="decoded_primary_audio";
    const auto copy=[&](const QString& key,const QJsonValue& v){if(v.isDouble()&&std::isfinite(v.toDouble()))result.insert(key,v);};
    copy("width",raw.value("width"));copy("height",raw.value("height"));
    const auto audio=raw.value("audio").toObject();
    if(!audio.isEmpty()){copy("rate",audio.value("rate"));copy("channels",audio.value("channels"));copy("decoded_seconds",audio.value("decoded_seconds"));}
    copy("duration_estimate_seconds",raw.value("duration_estimate_seconds"));
    copy("source_bit_depth",raw.value("source_bit_depth"));copy("source_tags",raw.value("source_tags"));
    copy("source_transfer_mask",raw.value("source_transfer_mask"));copy("source_hdr_metadata_mask",raw.value("source_hdr_metadata_mask"));
    copy("color_profile",raw.value("color_profile"));
    result["source_codec"]=bounded_text(raw.value("source_codec"));
    result["sample_domain"]=bounded_text(raw.value("sample_domain"));
    result["visual_projection_complete"]=raw.value("visual_projection_complete").toBool(false);
    const auto quality=family==0?raw.value("quality").toObject():raw;
    if(family==2)copy("clipped_fraction",audio.value("pcm_clipped_fraction"));else copy("clipped_fraction",quality.value("clipped_fraction"));
    const auto perceptual=quality.value("perceptual").toObject();
    copy("blur",perceptual.value("blur_reblur"));copy("blur_support",perceptual.value("blur_support"));
    copy("noise",perceptual.value("haar_noise_mad"));copy("noise_samples",perceptual.value("noise_samples"));
    copy("ringing",perceptual.value("ringing_proxy"));copy("grid",perceptual.value("weak_grid"));
    if(scope=="all_sequence_frames"){
        const auto frames=raw.value("frames").toArray();result["frames"]=frames.size();
        // The first frame's geometry is a separately labelled observation,
        // never an assertion that every page has that size.
        unsigned color_mask=0;
        for(const auto& frame:frames){const auto code=frame.toObject().value("color_domain").toInt(-1);if(code>=0&&code<=6)color_mask|=1u<<static_cast<unsigned>(code);}
        result["image_color_mask"]=static_cast<int>(color_mask);
        if(!frames.isEmpty()){
            const auto first=frames.first().toObject();copy("width",first.value("width"));copy("height",first.value("height"));
            const auto q=first.value("white_background").toObject(),p=q.value("perceptual").toObject();
            copy("clipped_fraction",q.value("clipped_fraction"));copy("blur",p.value("blur_reblur"));copy("blur_support",p.value("blur_support"));
            copy("noise",p.value("haar_noise_mad"));copy("noise_samples",p.value("noise_samples"));
        }
    }
    return result;
}
inline void aggregate(Summary& s,const QJsonObject& f,unsigned family){
    const QString medium=family==0?"Image":family==1?"Video":"Audio";
    const auto scope=f.value("scope").toString();
    if(f.isEmpty()){
        ++s.unavailable;s.add("Integrity","Decode unavailable — reason not certified");s.add("Quality",medium+" · unavailable");
        s.add("Calibrated quality",medium+" · unavailable");s.add("Metadata",medium+" · unknown");
        s.add("Source codec",medium+" · unknown");if(family!=2)s.add("Resolution","Unknown");
        if(family==1){s.add("Duration estimate","Unknown");s.add("HDR transfer","Video · unknown");}
        if(family==2){s.add("Audio rate","Unknown");s.add("Audio channels","Unknown");s.add("Source depth","Unknown");s.add("Decoded audio duration","Unknown");}
        return;
    }
    const bool full=f.value("complete").toBool();
    s.add("Integrity",!full?"Partial report":scope=="sampled_full_visible_frames"?"Sampled visible frames":
        scope=="native_samples_only"?"Native samples only":scope=="all_exr_parts_levels_channels"?"All EXR parts/levels/channels":
        scope=="all_sequence_frames"?"All sequence frames":scope=="all_decoded_visible_frames"?"All visible video frames":
        scope=="decoded_primary_audio"?"Primary audio decoded":scope=="single_full_image"?"Image decoded":"Reported scope unknown");
    double clip{};
    s.add("Quality",medium+" · clipping "+diagnostic(f.value("clipped_fraction")));
    const auto mos=f.value("mos").toObject();const auto score=mos.value("score").toDouble(-1);
    if(score>=0&&score<=100){
        const auto category=score<20?"0–20":score<40?"20–40":score<60?"40–60":score<80?"60–80":"80–100";
        s.add("Calibrated quality",medium+" · "+category);s.add("Calibration domain",mos.value("domain").toString());
    }else s.add("Calibrated quality",medium+" · unqualified / outside support");
    if(family!=2){
        const bool supported=fraction(f.value("blur_support"),clip)&&clip>=.002;
        s.add("Blur evidence",medium+" · "+(supported?diagnostic(f.value("blur")):QString("Insufficient support")));
        const bool noise_supported=f.value("noise_samples").toInteger(-1)>=64;
        s.add("Noise evidence",medium+" · "+(noise_supported?diagnostic(f.value("noise")):QString("Insufficient support")));
        const auto w=positive(f.value("width"),1000000),h=positive(f.value("height"),1000000);
        s.add("Resolution",w.isEmpty()||h.isEmpty()?"Unknown":w+" × "+h+(scope=="all_sequence_frames"?" (first frame)":""));
    }
    if(family!=0){
        const auto codec=bounded_text(f.value("source_codec"));s.add("Source codec",codec.isEmpty()?"Unknown":codec);
        const auto depth=positive(f.value("source_bit_depth"),64);
        s.add("Source depth",depth.isEmpty()?"Unknown":depth+" bit");
        s.add("Metadata",medium+" · tags "+tag_status(f.value("source_tags")));
        if(family==1){
            s.add("Duration estimate",f.value("duration_estimate_seconds").isDouble()?band(f.value("duration_estimate_seconds").toDouble()):"Unknown");
            const auto mask=f.value("source_transfer_mask").toInt(-1),hdr=f.value("source_hdr_metadata_mask").toInt(-1),profile=f.value("color_profile").toInt(-1);
            QString transfer="Unknown";
            if(mask==2)transfer="Declared SDR";else if(mask==4)transfer="PQ";else if(mask==8)transfer="HLG";
            else if(mask==16)transfer="Linear";else if(mask==32)transfer="Other";else if(mask>1&&(mask&(mask-1)))transfer="Mixed or partially unknown";
            else if(profile==2||profile==5)transfer="PQ decoded";else if(profile==3||profile==6)transfer="HLG decoded";
            s.add("HDR transfer",transfer);
            if(hdr>0&&hdr<=15){if(hdr&1)s.add("HDR side data","Mastering display");if(hdr&2)s.add("HDR side data","Content light");if(hdr&4)s.add("HDR side data","HDR10+ side data");if(hdr&8)s.add("HDR side data","Dolby Vision side data");}
            else s.add("HDR side data","Not observed / unknown");
        }
        if(family==2||f.contains("rate")){
            const auto rate=positive(f.value("rate"),768000),channels=positive(f.value("channels"),64);
            s.add("Audio rate",rate.isEmpty()?"Unknown":rate+" Hz");s.add("Audio channels",channels.isEmpty()?"Unknown":channels);
            s.add("Decoded audio duration",f.value("decoded_seconds").isDouble()?band(f.value("decoded_seconds").toDouble()):"Unknown");
        }
    }else{
        const auto domain=f.value("sample_domain").toString();
        const auto container=f.value("image_container").toObject();
        const auto format=container.value("format").toString();
        s.add("Source codec",format.isEmpty()?"Image · unknown":format);
        const auto tags=container.value("tags").toArray();
        QSet<QString> present;for(const auto& tag:tags)if(tag.isString())present.insert(tag.toString());
        const auto mask=f.value("image_color_mask").toInt();
        if(domain.startsWith("icc_")||(mask&4))present.insert("ICC");
        if(domain.startsWith("exif_")||(mask&64))present.insert("EXIF");
        for(const auto& tag:QStringList{"ICC","EXIF","XMP","IPTC","GPS","NCLX","CICP"}){
            const bool observed=present.contains(tag);
            s.add("Metadata","Image · "+tag+(observed?" present":" not observed / unknown"));
        }
        for(const auto& tag:present)if(tag=="Mastering display"||tag=="Content light")s.add("HDR side data","Image · "+tag);
        QString image_transfer;
        if((mask&16)&&(mask&32))image_transfer="Mixed PQ/HLG frames";
        else if(mask&16)image_transfer="PQ frame evidence";else if(mask&32)image_transfer="HLG frame evidence";
        else if(domain.startsWith("nclx_pq"))image_transfer="PQ native color route";
        else if(domain.startsWith("nclx_hlg"))image_transfer="HLG native color route";
        else if(!container.value("transfer").toString().isEmpty())image_transfer=container.value("transfer").toString()+" (container declaration)";
        else if(domain.contains("native_exr")||domain.contains("rgbe")||domain.contains("pfm"))image_transfer="Native floating/linear sample evidence";
        else if(mask&8)image_transfer="SDR NCLX frame evidence";
        s.add("HDR transfer","Image · "+(image_transfer.isEmpty()?QString("Unknown"):image_transfer));
        s.add("Container integrity",container.value("malformed").toBool()?"Structural extent error":container.value("complete").toBool()?"Recognized metadata structure":"Partial or unsupported structure");
    }
}
#ifdef Q_OS_WIN
struct Locked {
    std::vector<std::unique_ptr<quick_scan::Handle>> directories;
    std::unique_ptr<quick_scan::Handle> file;
};
inline std::unique_ptr<quick_scan::Handle> open_dir(const QString& path,bool list){
    const auto native=quick_scan::extended(path).toStdWString();
    auto h=std::make_unique<quick_scan::Handle>(CreateFileW(native.c_str(),FILE_READ_ATTRIBUTES|(list?FILE_LIST_DIRECTORY:0u),
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!quick_scan::safe_directory(h->value,path.size()==3)||!quick_scan::same_path(h->value,path))return {};
    return h;
}
inline bool lock_chain(const QString& root,const QString& expected,const QString& directory,Locked& lock){
    if(!quick_scan::fixed_path(root)||!quick_scan::contains_path(root,directory))return false;
    auto path=root.left(3).toUpper();auto base=open_dir(path,path==directory);if(!base)return false;
    lock.directories.push_back(std::move(base));
    bool root_verified=path.compare(root,Qt::CaseInsensitive)==0&&quick_scan::directory_identity(lock.directories.back()->value,path)==expected;
    for(const auto& part:directory.mid(3).split('/',Qt::SkipEmptyParts)){
        if(!quick_scan::component_name(part)||quick_scan::excluded_name(part))return false;
        path+=(path.endsWith('/')?QString():QString("/"))+part;
        auto next=open_dir(path,path==directory);if(!next)return false;
        if(path.compare(root,Qt::CaseInsensitive)==0)root_verified=quick_scan::directory_identity(next->value,path)==expected;
        lock.directories.push_back(std::move(next));
    }
    return root_verified;
}
inline bool open_file(const QString& path,Locked& lock){
    const auto native=quick_scan::extended(path).toStdWString();
    auto f=std::make_unique<quick_scan::Handle>(CreateFileW(native.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if(f->value==INVALID_HANDLE_VALUE||GetFileType(f->value)!=FILE_TYPE_DISK||!GetFileInformationByHandle(f->value,&info)||
        (info.dwFileAttributes&(quick_scan::excluded|FILE_ATTRIBUTE_DIRECTORY))||!quick_scan::same_path(f->value,path))return false;
    lock.file=std::move(f);return true;
}
inline bool rewind(HANDLE h){LARGE_INTEGER zero{};return SetFilePointerEx(h,zero,nullptr,FILE_BEGIN)!=FALSE;}
struct Entry{
    QString path,root,drive,volume,object,sha;unsigned family{};Count bytes{},allocated{},modified{};
    Count changed_time{};
    bool allocation_known{},decoded{},stable_identity{};
    std::vector<std::pair<quint64,quint64>> allocation_extents;
};
inline bool observe(Entry& e,HANDLE h){
    BY_HANDLE_FILE_INFORMATION info{};FILE_STANDARD_INFO standard{};
    if(!GetFileInformationByHandle(h,&info)||!GetFileInformationByHandleEx(h,FileStandardInfo,&standard,sizeof(standard))||
        standard.EndOfFile.QuadPart<0||standard.Directory||standard.DeletePending)return false;
    FILE_BASIC_INFO basic{};FILE_ID_INFO identity{};
    e.bytes=static_cast<Count>(standard.EndOfFile.QuadPart);
    if(GetFileInformationByHandleEx(h,FileBasicInfo,&basic,sizeof(basic))&&basic.ChangeTime.QuadPart>0&&
        GetFileInformationByHandleEx(h,FileIdInfo,&identity,sizeof(identity))){
        e.changed_time=static_cast<Count>(basic.ChangeTime.QuadPart);
        e.object=e.volume+"|"+QString::number(identity.VolumeSerialNumber,16)+"|"+
            QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(identity.FileId.Identifier),16).toHex());
    }
    e.modified=(static_cast<Count>(info.ftLastWriteTime.dwHighDateTime)<<32)|info.ftLastWriteTime.dwLowDateTime;
    const auto index=(static_cast<Count>(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
    if(e.object.isEmpty()&&index)e.object=e.volume+"|"+QString::number(static_cast<quint32>(info.dwVolumeSerialNumber),16)+"|"+QString::number(index,16);
    wchar_t fs[32]{};DWORD flags{};const auto native=QDir::toNativeSeparators(e.drive).toStdWString();
    // Report only a conservative allocated-byte candidate. A logical extent,
    // hardlink, shared extent, cloud placeholder or unknown FS is not evidence.
    const bool ntfs=GetVolumeInformationW(native.c_str(),nullptr,0,nullptr,nullptr,&flags,fs,32)&&QString::fromWCharArray(fs)=="NTFS";
    e.stable_identity=ntfs&&e.changed_time!=0&&!e.object.isEmpty();
    if(ntfs&&
        !(flags&0x08000000u)&&!(info.dwFileAttributes&(FILE_ATTRIBUTE_COMPRESSED|FILE_ATTRIBUTE_SPARSE_FILE|FILE_ATTRIBUTE_ENCRYPTED))&&
        standard.NumberOfLinks==1&&info.nNumberOfLinks==1&&!e.object.isEmpty()&&standard.AllocationSize.QuadPart>=0){
        e.allocation_known=true;e.allocated=static_cast<Count>(standard.AllocationSize.QuadPart);
    }
    return true;
}
inline bool physical_extents(Entry& e,HANDLE h){
    e.allocation_extents.clear();
    if(!e.allocation_known)return false;
    if(!e.allocated)return true;
    DWORD sectors{},bytes_per_sector{},free_clusters{},total_clusters{};
    const auto root=QDir::toNativeSeparators(e.drive).toStdWString();
    if(!GetDiskFreeSpaceW(root.c_str(),&sectors,&bytes_per_sector,&free_clusters,&total_clusters)||!sectors||!bytes_per_sector)return false;
    const auto cluster=static_cast<quint64>(sectors)*bytes_per_sector;
    if(!cluster||e.allocated%cluster)return false;
    STARTING_VCN_INPUT_BUFFER input{};quint64 count=0;
    alignas(RETRIEVAL_POINTERS_BUFFER) std::array<std::byte,65536> buffer{};
    for(unsigned calls=0;calls<4096;++calls){
        DWORD actual{};const BOOL ok=DeviceIoControl(h,FSCTL_GET_RETRIEVAL_POINTERS,&input,sizeof(input),buffer.data(),static_cast<DWORD>(buffer.size()),&actual,nullptr);
        const auto error=ok?ERROR_SUCCESS:GetLastError();
        constexpr auto header=offsetof(RETRIEVAL_POINTERS_BUFFER,Extents);
        if((!ok&&error!=ERROR_MORE_DATA)||actual<header)return false;
        const auto* data=reinterpret_cast<const RETRIEVAL_POINTERS_BUFFER*>(buffer.data());
        if(!data->ExtentCount||data->ExtentCount>(actual-header)/sizeof(data->Extents[0])||data->StartingVcn.QuadPart!=input.StartingVcn.QuadPart)return false;
        auto prior=data->StartingVcn.QuadPart;
        for(DWORD i=0;i<data->ExtentCount;++i){
            const auto next=data->Extents[i].NextVcn.QuadPart,lcn=data->Extents[i].Lcn.QuadPart;
            if(next<=prior||lcn<0)return false;
            const auto clusters=static_cast<quint64>(next-prior),start=static_cast<quint64>(lcn);
            if(clusters>std::numeric_limits<quint64>::max()-start||clusters>std::numeric_limits<quint64>::max()-count||e.allocation_extents.size()>=65536)return false;
            e.allocation_extents.emplace_back(start,start+clusters);count+=clusters;prior=next;
        }
        if(ok){
            if(count!=e.allocated/cluster)return false;
            std::sort(e.allocation_extents.begin(),e.allocation_extents.end());
            for(std::size_t i=1;i<e.allocation_extents.size();++i)if(e.allocation_extents[i-1].second>e.allocation_extents[i].first)return false;
            return true;
        }
        input.StartingVcn.QuadPart=prior;
    }
    return false;
}
inline QString cache_path(){
    const auto parent=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if(parent.isEmpty())return {};
    return QDir(parent).filePath("dashboard-evidence-"+quick_scan_authority::settings_application()+".sqlite");
}
class Cache{
    QString connection_,generation_;QSqlDatabase db_;QString revision_;std::unique_ptr<QLockFile> lock_;
    bool active_{},write_failed_{};
    static QString root_key(const QString& root){return QString::fromLatin1(hash_bytes(root.toUtf8()));}
    QJsonObject read_body(const QByteArray& body,const QString& key){
        const auto envelope=QJsonDocument::fromJson(quick_scan_authority::protect(body,false)).object();
        if(envelope.value("scope")!=generation_||envelope.value("key")!=key)return {};
        return envelope.value("data").toObject();
    }
public:
    explicit Cache(QString generation):connection_("dashboard-"+QUuid::createUuid().toString(QUuid::WithoutBraces)),generation_(std::move(generation)){
        const auto path=cache_path();if(path.isEmpty())return;
        const QFileInfo parent(QFileInfo(path).absolutePath());
        if(parent.filePath().isEmpty()||!QDir().mkpath(parent.filePath())||QFileInfo(parent.filePath()).isSymLink()||QFileInfo(path).isSymLink())return;
        lock_=std::make_unique<QLockFile>(path+".lock");if(!lock_->tryLock(0))return;
        db_=QSqlDatabase::addDatabase("QSQLITE",connection_);db_.setDatabaseName(path);db_.setConnectOptions("QSQLITE_BUSY_TIMEOUT=2000");
        if(!db_.open())return;QSqlQuery q(db_);
        if(!q.exec("PRAGMA trusted_schema=OFF")||!q.exec("PRAGMA secure_delete=ON")||!q.exec("PRAGMA synchronous=FULL")||
           !q.exec("CREATE TABLE IF NOT EXISTS proofs(scope TEXT,k TEXT,body BLOB NOT NULL,PRIMARY KEY(scope,k)) WITHOUT ROWID")||
           !q.exec("CREATE TABLE IF NOT EXISTS inventory_v2(scope TEXT,k TEXT,root TEXT,body BLOB NOT NULL,PRIMARY KEY(scope,k)) WITHOUT ROWID")||
           !q.exec("CREATE TABLE IF NOT EXISTS pending_v2(scope TEXT,k TEXT,root TEXT,rev TEXT,body BLOB NOT NULL,PRIMARY KEY(scope,k)) WITHOUT ROWID")||
           !q.exec("CREATE INDEX IF NOT EXISTS inventory_root ON inventory_v2(scope,root)")||
           !q.exec("CREATE INDEX IF NOT EXISTS pending_revision ON pending_v2(scope,rev,root)")||
           !q.exec("CREATE TABLE IF NOT EXISTS listings(scope TEXT,k TEXT,root TEXT,part INTEGER,body BLOB NOT NULL,PRIMARY KEY(scope,k,part)) WITHOUT ROWID")||
           !q.exec("CREATE TABLE IF NOT EXISTS pending_listings(scope TEXT,k TEXT,root TEXT,rev TEXT,part INTEGER,body BLOB NOT NULL,PRIMARY KEY(scope,k,part)) WITHOUT ROWID")||
           !q.exec("CREATE INDEX IF NOT EXISTS listing_root ON listings(scope,root)")||
           !q.exec("CREATE INDEX IF NOT EXISTS pending_listing_root ON pending_listings(scope,rev,root)")||
           !q.exec("CREATE TABLE IF NOT EXISTS journals(scope TEXT,k TEXT,body BLOB NOT NULL,PRIMARY KEY(scope,k)) WITHOUT ROWID")){db_.close();return;}
        for(const auto* table:{"proofs","inventory_v2","pending_v2","listings","pending_listings","journals"}){
            q.prepare(QString("DELETE FROM ")+QString::fromLatin1(table)+" WHERE scope<>?");q.addBindValue(generation_);
            if(!q.exec()){db_.close();return;}
        }
        if(!q.exec("DROP TABLE IF EXISTS inventory"))db_.close();
    }
    ~Cache(){if(db_.isValid()){db_.close();db_=QSqlDatabase();QSqlDatabase::removeDatabase(connection_);}}
    QJsonObject read(const QString& table,const QString& key){
        if(!db_.isOpen()||(table!="proofs"&&table!="inventory_v2"&&table!="pending_v2"&&table!="journals"))return {};
        QSqlQuery q(db_);q.prepare("SELECT body FROM "+table+" WHERE scope=? AND k=?");q.addBindValue(generation_);q.addBindValue(key);
        if(!q.exec()||!q.next())return {};
        return read_body(q.value(0).toByteArray(),key);
    }
    bool put(const QString& table,const QString& key,const QJsonObject& data){
        if(!active_||!db_.isOpen()||!quick_scan_authority::active(generation_)||(table!="proofs"&&table!="pending_v2"))return false;
        const auto sealed=quick_scan_authority::protect(QJsonDocument(QJsonObject{{"scope",generation_},{"key",key},{"data",data}}).toJson(QJsonDocument::Compact),true);
        if(sealed.isEmpty())return false;
        QSqlQuery q(db_);
        q.prepare(table=="pending_v2"?"INSERT OR REPLACE INTO pending_v2 VALUES(?,?,?,?,?)":"INSERT OR REPLACE INTO proofs VALUES(?,?,?)");
        q.addBindValue(generation_);q.addBindValue(key);
        if(table=="pending_v2"){q.addBindValue(root_key(data.value("root").toString()));q.addBindValue(revision_);}
        q.addBindValue(sealed);return q.exec();
    }
    bool begin(){
        if(!db_.isOpen()||!quick_scan_authority::active(generation_))return false;
        revision_=QUuid::createUuid().toString(QUuid::WithoutBraces);active_=true;return true;
    }
    static QString inventory_key(const Entry& e){return QString::fromLatin1(hash_bytes(e.path.toUtf8()));}
    static QJsonObject identity(const Entry& e){
        return {{"path",e.path},{"root",e.root},{"object",e.object},{"volume",e.volume},{"bytes",static_cast<qint64>(e.bytes)},
            {"modified",QString::number(e.modified)},{"changed",QString::number(e.changed_time)},{"family",static_cast<int>(e.family)}};
    }
    QString prior_digest(const Entry& e){
        if(!e.stable_identity)return {};
        for(const auto& table:QStringList{"pending_v2","inventory_v2"}){
            auto old=read(table,inventory_key(e));const auto sha=old.take("sha").toString();
            if(old==identity(e)&&valid_sha(sha))return sha;
        }
        return {};
    }
    void inventory(const Entry& e,State& state){
        if(!active_)return;
        const auto key=inventory_key(e);const auto old=read("inventory_v2",key);
        auto row=identity(e);row.insert("sha",e.sha);
        if(old.isEmpty())++state.added;else if(old==row)++state.unchanged;else ++state.changed;
        // Each pending row is durable, but is never a published inventory.
        // Restart reconciles current directory entries and identity before reuse.
        if(!put("pending_v2",key,row))write_failed_=true;
    }
    struct Listing{QStringList files,folders;Count excluded{};};
    QJsonObject previous_journal(const QString& root){return read("journals",root_key(root));}
    std::optional<Listing> previous_listing(const QString& root,const QString& path,quint64 id){
        if(!active_||!id)return {};
        const auto key=root_key(path);QSqlQuery q(db_);
        q.prepare("SELECT part,body FROM listings WHERE scope=? AND k=? AND root=? ORDER BY part");
        q.addBindValue(generation_);q.addBindValue(key);q.addBindValue(root_key(root));
        if(!q.exec()||!q.next()||q.value(0).toInt()!=0)return {};
        const auto head=read_body(q.value(1).toByteArray(),key+":0");
        if(head.value("root").toString()!=root||head.value("path").toString()!=path||head.value("id").toString()!=QString::number(id))return {};
        const auto parts=head.value("parts").toInt(-1);
        const auto count=head.value("count").toInteger(-1),excluded=head.value("excluded").toInteger(-1);
        if(parts<0||parts>200000||count<0||count>2000000||excluded<0)return {};
        Listing result;result.excluded=static_cast<Count>(excluded);QSet<QString> seen;
        for(int i=1;i<=parts;++i){
            if(!q.next()||q.value(0).toInt()!=i)return {};
            const auto data=read_body(q.value(1).toByteArray(),key+":"+QString::number(i)).value("entries").toArray();
            if(data.isEmpty())return {};
            for(const auto& value:data){
                const auto row=value.toArray();if(row.size()!=2||!row[0].isString()||!row[1].isBool())return {};
                const auto name=row[0].toString();if(!quick_scan::component_name(name)||quick_scan::excluded_name(name)||name.endsWith('.')||name.endsWith(' ')||seen.contains(name))return {};
                seen.insert(name);if(seen.size()>count)return {};
                (row[1].toBool()?result.folders:result.files)<<name;
            }
        }
        if(q.next()||q.lastError().isValid()||seen.size()!=count)return {};
        return result;
    }
    bool save_listing(const QString& root,const QString& path,quint64 id,const Listing& listing){
        if(!active_||!quick_scan_authority::active(generation_))return false;
        const auto key=root_key(path);
        const auto write=[&](int part,const QJsonObject& data){
            const auto body=quick_scan_authority::protect(QJsonDocument(QJsonObject{{"scope",generation_},{"key",key+":"+QString::number(part)},{"data",data}}).toJson(QJsonDocument::Compact),true);
            if(body.isEmpty())return false;
            QSqlQuery q(db_);q.prepare("INSERT OR REPLACE INTO pending_listings VALUES(?,?,?,?,?,?)");
            q.addBindValue(generation_);q.addBindValue(key);q.addBindValue(root_key(root));q.addBindValue(revision_);q.addBindValue(part);q.addBindValue(body);return q.exec();
        };
        int part=0;QJsonArray chunk;qsizetype budget=0;
        const auto flush=[&]{if(chunk.isEmpty())return true;if(!write(++part,QJsonObject{{"entries",chunk}}))return false;chunk={};budget=0;return true;};
        for(const auto* list:{&listing.folders,&listing.files})for(const auto& name:*list){
            // UTF-8 and JSON escaping upper bound per UTF-16 code unit.
            const auto cost=6*name.size()+32;if(budget+cost>16000&&!flush())return false;
            budget+=cost;chunk.append(QJsonArray{name,list==&listing.folders});
        }
        if(!flush())return false;
        const auto count=listing.files.size()+listing.folders.size();
        return write(0,QJsonObject{{"root",root},{"path",path},{"id",QString::number(id)},{"parts",part},
            {"count",static_cast<qint64>(count)},{"excluded",static_cast<qint64>(listing.excluded)}});
    }
    void finish(bool complete,const QStringList& roots,State& state,const QMap<QString,QJsonObject>& anchors){
        if(!active_||write_failed_||!complete||roots.isEmpty()||!quick_scan_authority::active(generation_)||!db_.transaction())return;
        QSqlQuery q(db_);Count removed=0;bool ok=true;
        for(const auto& root:roots){
            const auto key=root_key(root);
            q.prepare("DELETE FROM inventory_v2 WHERE scope=? AND root=? AND k NOT IN (SELECT k FROM pending_v2 WHERE scope=? AND root=? AND rev=?)");
            q.addBindValue(generation_);q.addBindValue(key);q.addBindValue(generation_);q.addBindValue(key);q.addBindValue(revision_);
            if(!q.exec()){ok=false;break;}if(q.numRowsAffected()>0)removed+=static_cast<Count>(q.numRowsAffected());
            q.prepare("INSERT OR REPLACE INTO inventory_v2 SELECT scope,k,root,body FROM pending_v2 WHERE scope=? AND root=? AND rev=?");
            q.addBindValue(generation_);q.addBindValue(key);q.addBindValue(revision_);if(!q.exec()){ok=false;break;}
            q.prepare("DELETE FROM pending_v2 WHERE scope=? AND root=?");q.addBindValue(generation_);q.addBindValue(key);if(!q.exec()){ok=false;break;}
            q.prepare("DELETE FROM listings WHERE scope=? AND root=?");q.addBindValue(generation_);q.addBindValue(key);if(!q.exec()){ok=false;break;}
            q.prepare("INSERT OR REPLACE INTO listings SELECT scope,k,root,part,body FROM pending_listings WHERE scope=? AND root=? AND rev=?");
            q.addBindValue(generation_);q.addBindValue(key);q.addBindValue(revision_);if(!q.exec()){ok=false;break;}
            q.prepare("DELETE FROM pending_listings WHERE scope=? AND root=?");q.addBindValue(generation_);q.addBindValue(key);if(!q.exec()){ok=false;break;}
            q.prepare("DELETE FROM journals WHERE scope=? AND k=?");q.addBindValue(generation_);q.addBindValue(key);if(!q.exec()){ok=false;break;}
            if(anchors.contains(root)){
                const auto body=quick_scan_authority::protect(QJsonDocument(QJsonObject{{"scope",generation_},{"key",key},{"data",anchors.value(root)}}).toJson(QJsonDocument::Compact),true);
                if(body.isEmpty()){ok=false;break;}
                q.prepare("INSERT INTO journals VALUES(?,?,?)");q.addBindValue(generation_);q.addBindValue(key);q.addBindValue(body);if(!q.exec()){ok=false;break;}
            }
        }
        if(!ok||!quick_scan_authority::active(generation_)||!db_.commit()){db_.rollback();return;}
        state.removed=removed;state.index_published=true;
    }
};
inline void purge(){
    const auto path=cache_path();if(path.isEmpty())return;
    QLockFile lock(path+".lock");if(!lock.tryLock(0))return;
    if(QFileInfo(path).isFile()&&!QFileInfo(path).isSymLink())QFile::remove(path);
    for(const auto* suffix:{"-journal","-wal","-shm"}){const auto p=path+QString::fromLatin1(suffix);if(QFileInfo(p).isFile()&&!QFileInfo(p).isSymLink())QFile::remove(p);}
}
class Runner{
    QString generation_,bin_;QJsonObject roots_;std::atomic_bool& stop_;std::function<void(State)> notify_;
    State state_;QElapsedTimer throttle_,grant_timer_;bool revoked_{},limited_{},grant_valid_{true};
    LibraryPreviewRuntime runtime_;std::unique_ptr<Cache> cache_;std::vector<Entry> entries_;
    dashboard_mos_qt::Model visual_model_,audio_model_;
    QHash<QString,QString> binary_hashes_;
    std::optional<QSet<quint64>> dirty_directories_;
    QMap<QString,QSet<quint64>> observed_ids_;
    QMap<QString,QJsonObject> journal_anchors_;
    QMap<QString,dashboard_journal_qt::Cursor> journal_starts_;
    QMap<QString,QString> journal_volumes_;
    QMap<QString,std::shared_ptr<dashboard_journal_qt::ChangeGuard>> change_guards_;
    bool live(){
        if(stop_.load()||revoked_)return false;
        if(!grant_timer_.isValid()||grant_timer_.elapsed()>=250){
            grant_timer_.restart();grant_valid_=quick_scan_authority::active(generation_);revoked_=!grant_valid_;
        }
        return grant_valid_;
    }
    void publish(const QString& stage,bool final=false){
        state_.stage=stage;state_.running=!final;
        if((final||!throttle_.isValid()||throttle_.elapsed()>=1000)&&live()){throttle_.restart();notify_(state_);}
    }
    template<class F>void each(const Entry& e,F fn){fn(state_.overall);fn(state_.volumes[e.drive]);}
    QString fingerprint(HANDLE h,Count size){
        if(!rewind(h))return {};
        QCryptographicHash hash(QCryptographicHash::Sha256);QByteArray bytes(256*1024,Qt::Uninitialized);Count seen=0;
        while(seen<size){
            if(!live())return {};DWORD got{};
            const auto want=static_cast<DWORD>(std::min<Count>(size-seen,static_cast<Count>(bytes.size())));
            if(!ReadFile(h,bytes.data(),want,&got,nullptr)||got!=want)return {};
            hash.addData(QByteArrayView(bytes.constData(),static_cast<qsizetype>(got)));seen+=got;
        }
        return QString::fromLatin1(hash.result().toHex());
    }
    bool locked(const Entry& e,Locked& l){
        if(!live()||!lock_chain(e.root,roots_.value(e.root).toString(),QFileInfo(e.path).absolutePath(),l)||!open_file(e.path,l))return false;
        Entry now=e;now.object.clear();now.allocation_known=false;now.allocated=0;
        return observe(now,l.file->value)&&now.bytes==e.bytes&&now.modified==e.modified&&now.changed_time==e.changed_time&&now.object==e.object&&
            fingerprint(l.file->value,e.bytes)==e.sha;
    }
    QByteArray invoke(const QString& program,const QStringList& args){
        if(!live())return {};
        QProcess p;p.start(program,args);
        if(!p.waitForStarted(3000))return {};
        QByteArray result;QElapsedTimer timer;timer.start();bool valid=true;
        while(p.state()!=QProcess::NotRunning){
            p.waitForFinished(100);
            const auto part=p.readAllStandardOutput();p.readAllStandardError();
            if(part.size()>8*1024*1024-result.size()){valid=false;break;}result+=part;
            if(!live()||timer.elapsed()>240000){valid=false;break;}
        }
        if(p.state()!=QProcess::NotRunning){p.kill();p.waitForFinished(3000);}
        const auto tail=p.readAllStandardOutput();
        if(!valid||!live()||p.exitStatus()!=QProcess::NormalExit||p.exitCode()!=0||tail.size()>8*1024*1024-result.size())return {};
        return result+tail;
    }
    QString runtime_key(const QStringList& cmd){
        if(cmd.size()!=7)return {};
        const auto cli=cmd[0];
        if(!binary_hashes_.contains(cli)){
            QFile file(cli);QCryptographicHash hash(QCryptographicHash::Sha256);
            if(!file.open(QIODevice::ReadOnly)||file.size()<=0||file.size()>128*1024*1024||!hash.addData(&file))return {};
            binary_hashes_.insert(cli,QString::fromLatin1(hash.result().toHex()));
        }
        if(!valid_sha(cmd[5]))return {};
        return binary_hashes_.value(cli)+":"+cmd[5]+":dashboard-facts-v4:"+visual_model_.digest()+":"+audio_model_.digest();
    }
    QStringList command(const Entry& e,const QString& mode){
        auto cmd=runtime_.command(e.path,e.family!=0,bin_);
        if(cmd.size()==7)cmd[1]=mode;return cmd;
    }
    void analyze(Entry& e,HANDLE h){
        e.sha=cache_->prior_digest(e);
        if(e.sha.isEmpty())e.sha=fingerprint(h,e.bytes);else ++state_.hash_reused;
        if(e.sha.isEmpty()){++state_.errors;each(e,[](Summary& s){++s.unavailable;s.add("Integrity","Source read failed");});return;}
        each(e,[](Summary& s){++s.hashed;});cache_->inventory(e,state_);
        auto cmd=command(e,e.family==0?"image-quality-appcontainer":e.family==1?"video-quality-all-frames-appcontainer":"audio-quality-appcontainer");
        const auto runtime=runtime_key(cmd);
        QJsonObject evidence;bool reused=false;
        if(!runtime.isEmpty()){
            const auto key=QString::fromLatin1(hash_bytes((runtime+":"+QString::number(e.family)+":"+e.sha).toUtf8()));
            evidence=cache_->read("proofs",key);
            if(evidence.value("sha").toString()==e.sha&&evidence.value("complete").toBool())reused=true;
            else{
                const auto raw=QJsonDocument::fromJson(invoke(cmd.first(),cmd.mid(1))).object();
                evidence=facts(raw,e.sha,e.family);
                if(!evidence.isEmpty()){
                    const auto prediction=(e.family==2?audio_model_:visual_model_).predict(dashboard_mos_qt::features(raw,e.family));
                    if(prediction)evidence["mos"]=QJsonObject{{"score",prediction->score},{"lower",prediction->lower},{"upper",prediction->upper},{"domain",prediction->domain}};
                }
                if(!evidence.isEmpty()&&evidence.value("complete").toBool())cache_->put("proofs",key,evidence);
            }
        }
        if(e.family!=0&&!runtime.isEmpty()){
            auto audit_cmd=cmd;audit_cmd[1]="av-audit-appcontainer";
            const auto audit_key=QString::fromLatin1(hash_bytes((runtime+":av-audit-v1:"+e.sha).toUtf8()));
            auto audit=cache_->read("proofs",audit_key);
            if(audit.value("source_sha256").toString()!=e.sha){
                audit=QJsonDocument::fromJson(invoke(audit_cmd.first(),audit_cmd.mid(1))).object();
                if(audit.value("source_sha256").toString()==e.sha&&audit.value("review_only").toBool()&&!audit.value("mutation_authorized").toBool(true)&&
                    audit.value("packet_walk_complete").toBool()&&audit.value("streams").toArray().size()<=32)cache_->put("proofs",audit_key,audit);
                else audit={};
            }
            if(audit.isEmpty())each(e,[](Summary& sum){sum.add("Container integrity","AV packet/stream audit unavailable");});
            else{
                bool all_media=true;Count media_streams=0,packet_only=0;
                for(const auto& value:audit.value("streams").toArray()){
                    const auto row=value.toObject();const auto type=row.value("type").toInt(-1),status=row.value("status").toInt(-1);
                    if(type==1||type==2){++media_streams;all_media=all_media&&status==1;}else ++packet_only;
                    each(e,[&](Summary& sum){
                        sum.add("Stream integrity",status==1?"Decoded to EOF":status==2?"Decode failed":status==3?"Unsupported decoder":"Packet-only stream");
                        sum.add("Stream metadata",tag_status(row.value("tags")));
                    });
                }
                each(e,[&](Summary& sum){sum.add("Container integrity",all_media&&media_streams&&!packet_only?"All AV streams decoded; packet walk complete":
                    all_media&&media_streams?"AV streams decoded; ancillary packet-only":"Packet walk complete; stream decode incomplete");});
            }
        }
        if(e.family==0){
            const auto container=dashboard_image_evidence::inspect(e.bytes,[&](quint64 offset,qsizetype length){
                if(!live()||offset>e.bytes||static_cast<quint64>(length)>e.bytes-offset)return QByteArray{};
                LARGE_INTEGER pos{};pos.QuadPart=static_cast<LONGLONG>(offset);
                if(!SetFilePointerEx(h,pos,nullptr,FILE_BEGIN))return QByteArray{};
                QByteArray data(length,Qt::Uninitialized);DWORD actual{};
                if(!ReadFile(h,data.data(),static_cast<DWORD>(length),&actual,nullptr)||actual!=static_cast<DWORD>(length))return QByteArray{};
                return data;
            }).json();
            if(evidence.isEmpty()){
                each(e,[&](Summary& sum){sum.add("Container integrity",container.value("malformed").toBool()?"Structural extent error":"Unverified container");});
            }else evidence.insert("image_container",container);
        }
        e.decoded=!evidence.isEmpty()&&evidence.value("complete").toBool();
        each(e,[&](Summary& s){if(e.decoded){++s.decoded;if(reused)++s.reused;}aggregate(s,evidence,e.family);});
    }
    void walk(const QString& root,const QString& path,const QString& volume,unsigned depth){
        if(!live()||limited_)return;
        if(depth>128){++state_.errors;return;}
        auto directory=open_dir(path,true);if(!directory){++state_.errors;return;}
        const auto id=dashboard_journal_qt::file_reference(directory->value);
        if(id)observed_ids_[root].insert(id);
        const auto drive=root.left(3).toUpper();
        const auto parent=path==root?QString():QFileInfo(path).absolutePath();
        for(auto* summary:{&state_.overall,&state_.volumes[drive]}){
            summary->folders[path];summary->parents[path]=parent;
        }
        std::optional<Cache::Listing> prior;
        if(id&&dirty_directories_&&!dirty_directories_->contains(id))prior=cache_->previous_listing(root,path,id);
        Cache::Listing listing;
        if(prior){listing=std::move(*prior);++state_.directories_reused;}
        else{
            ++state_.directories_enumerated;WIN32_FIND_DATAW data{};
            const auto pattern=quick_scan::extended(path+(path.endsWith('/')?QString():QString("/"))+"*").toStdWString();
            struct Find{HANDLE handle;~Find(){if(handle!=INVALID_HANDLE_VALUE)FindClose(handle);}} find{FindFirstFileW(pattern.c_str(),&data)};
            if(find.handle==INVALID_HANDLE_VALUE){
                if(GetLastError()!=ERROR_FILE_NOT_FOUND){++state_.errors;return;}
            }else{
                do{
                    if(!live())return;
                    const auto name=QString::fromWCharArray(data.cFileName);if(name=="."||name=="..")continue;
                    if(!quick_scan::component_name(name)||quick_scan::excluded_name(name)||name.endsWith('.')||name.endsWith(' ')||(data.dwFileAttributes&quick_scan::excluded)){++listing.excluded;continue;}
                    if(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)listing.folders<<name;
                    else{
                        const auto extension=("."+QFileInfo(name).suffix().toLower()).toUtf8();
                        if(media::find_format(std::u8string_view(reinterpret_cast<const char8_t*>(extension.constData()),static_cast<std::size_t>(extension.size()))))listing.files<<name;
                    }
                    if(listing.files.size()+listing.folders.size()>2000000){limited_=true;return;}
                }while(FindNextFileW(find.handle,&data));
                if(GetLastError()!=ERROR_NO_MORE_FILES){++state_.errors;return;}
            }
        }
        if(!cache_->save_listing(root,path,id,listing)){++state_.errors;return;}
        state_.excluded+=listing.excluded;
        for(const auto& name:listing.files){
            if(!live()||limited_)return;
            const auto child=path+(path.endsWith('/')?QString():QString("/"))+name;
            const auto extension=("."+QFileInfo(name).suffix().toLower()).toUtf8();
            const auto* format=media::find_format(std::u8string_view(reinterpret_cast<const char8_t*>(extension.constData()),static_cast<std::size_t>(extension.size())));
            if(!format){++state_.errors;continue;}
            if(entries_.size()>=2000000){limited_=true;return;}
            Entry e;e.path=child;e.root=root;e.drive=drive;e.volume=volume;e.family=storage_profile_qt::family(*format)-1;
            each(e,[](Summary& sum){++sum.discovered;});
            Locked lock;if(!open_file(child,lock)||!observe(e,lock.file->value)){++state_.errors;each(e,[](Summary& sum){++sum.unavailable;sum.add("Integrity","Source inaccessible");});continue;}
            const auto reference=dashboard_journal_qt::file_reference(lock.file->value);if(reference)observed_ids_[root].insert(reference);
            for(auto folder=path;;folder=QFileInfo(folder).absolutePath()){
                const storage_profile::Count delta{1,e.bytes};
                if(!state_.overall.folders[folder].merge(delta)||!state_.volumes[e.drive].folders[folder].merge(delta)){++state_.errors;limited_=true;return;}
                if(folder==root)break;
                if(!quick_scan::contains_path(root,folder)||folder.size()<=3){++state_.errors;return;}
            }
            analyze(e,lock.file->value);entries_.push_back(std::move(e));publish("Analyzing authorized media");
        }
        for(const auto& name:listing.folders){
            if(!live()||limited_)return;walk(root,path+(path.endsWith('/')?QString():QString("/"))+name,volume,depth+1);
        }
    }
    bool equal(const Entry& a,const Entry& b){
        if(a.bytes!=b.bytes||a.sha!=b.sha)return false;Locked x,y;
        if(!locked(a,x)||!locked(b,y)||!rewind(x.file->value)||!rewind(y.file->value))return false;
        QByteArray left(256*1024,Qt::Uninitialized),right(left.size(),Qt::Uninitialized);Count done=0;
        while(done<a.bytes){
            if(!live())return false;
            const auto want=static_cast<DWORD>(std::min<Count>(a.bytes-done,static_cast<Count>(left.size())));
            DWORD nx{},ny{};if(!ReadFile(x.file->value,left.data(),want,&nx,nullptr)||!ReadFile(y.file->value,right.data(),want,&ny,nullptr)||nx!=want||ny!=want||
                std::memcmp(left.constData(),right.constData(),static_cast<std::size_t>(want)))return false;
            done+=want;
        }
        return true;
    }
    std::vector<qsizetype> exact(){
        QMap<QString,std::vector<qsizetype>> groups;
        QMap<QString,QMap<quint64,quint64>> observed_extents;
        QSet<QString> objects;std::vector<qsizetype> representatives;
        for(qsizetype i=0;i<static_cast<qsizetype>(entries_.size());++i){
            if(!live())break;const auto& e=entries_[static_cast<std::size_t>(i)];
            if(!e.object.isEmpty()&&objects.contains(e.object))continue;
            if(!e.object.isEmpty())objects.insert(e.object);
            if(valid_sha(e.sha))groups[e.sha].push_back(i);
        }
        for(auto it=groups.begin();it!=groups.end()&&live();++it){
            std::vector<std::vector<qsizetype>> verified;
            for(auto index:it.value()){
                const auto& e=entries_[static_cast<std::size_t>(index)];bool assigned=false;
                for(auto& bucket:verified)if(equal(entries_[static_cast<std::size_t>(bucket.front())],e)){bucket.push_back(index);assigned=true;break;}
                if(!assigned)verified.push_back({index});
            }
            for(const auto& bucket:verified){
                representatives.push_back(bucket.front());
                if(bucket.size()<2)continue;
                QSet<QString> drives,volumes;for(auto index:bucket){const auto& e=entries_[static_cast<std::size_t>(index)];drives.insert(e.drive);volumes.insert(e.volume);}
                ++state_.overall.exact_groups;state_.overall.duplicate_members+=static_cast<Count>(bucket.size());
                if(volumes.size()>1)++state_.overall.cross_volume_groups;
                for(const auto& drive:drives){auto& s=state_.volumes[drive];++s.exact_groups;if(volumes.size()>1)++s.cross_volume_groups;}
                // Deterministic keeper; never delete. Only single-link distinct
                // objects with current allocation evidence contribute candidates.
                for(std::size_t i=0;i<bucket.size();++i){
                    const auto& e=entries_[static_cast<std::size_t>(bucket[i])];++state_.volumes[e.drive].duplicate_members;if(!i)continue;
                    Locked lock;Entry now=e;now.object.clear();now.allocation_known=false;now.allocated=0;
                    bool allocation_verified=!e.object.isEmpty()&&locked(e,lock)&&observe(now,lock.file->value)&&physical_extents(now,lock.file->value);
                    if(allocation_verified){
                        auto& extents=observed_extents[e.volume];
                        for(const auto& extent:now.allocation_extents){
                            auto next=extents.lowerBound(extent.first);
                            if(next!=extents.end()&&next.key()<extent.second){allocation_verified=false;break;}
                            if(next!=extents.begin()){auto prior=next;--prior;if(prior.value()>extent.first){allocation_verified=false;break;}}
                        }
                        if(allocation_verified)for(const auto& extent:now.allocation_extents)extents.insert(extent.first,extent.second);
                    }
                    if(allocation_verified)each(e,[&](Summary& sum){if(now.allocated<=std::numeric_limits<Count>::max()-sum.allocation_candidates)sum.allocation_candidates+=now.allocated;});
                    else each(e,[](Summary& sum){++sum.allocation_unknown;});
                }
            }
        }
        return representatives;
    }
    void outliers(){
        const auto calculate=[&](Summary& sum,const QString& drive){
            for(unsigned family=0;family<3;++family){
                std::vector<Count> sizes;
                for(const auto& entry:entries_)if(entry.family==family&&(drive.isEmpty()||entry.drive==drive))sizes.push_back(entry.bytes);
                const QString category=family==0?"Images":family==1?"Videos":"Audio";
                if(sizes.size()<8){sum.add("Size outliers",category+" · insufficient sample",static_cast<Count>(sizes.size()));continue;}
                std::sort(sizes.begin(),sizes.end());
                const auto quantile=[&](double q){
                    const double at=q*static_cast<double>(sizes.size()-1);
                    const auto lo=static_cast<std::size_t>(std::floor(at)),hi=static_cast<std::size_t>(std::ceil(at));
                    const auto left=std::log1p(static_cast<double>(sizes[lo])),right=std::log1p(static_cast<double>(sizes[hi]));
                    return left+(at-static_cast<double>(lo))*(right-left);
                };
                const auto q1=quantile(.25),q3=quantile(.75),iqr=q3-q1;
                for(auto size:sizes){
                    const auto value=std::log1p(static_cast<double>(size));
                    const bool low=value<q1-3*iqr-1e-12,high=value>q3+3*iqr+1e-12;
                    sum.add("Size outliers",category+(low?" · unusually small":high?" · unusually large":" · typical"));
                    if(low||high){++sum.outlier_files;if(size<=std::numeric_limits<Count>::max()-sum.outlier_bytes)sum.outlier_bytes+=size;}
                }
            }
        };
        calculate(state_.overall,{});
        for(auto it=state_.volumes.begin();it!=state_.volumes.end();++it)calculate(it.value(),it.key());
    }
    struct SignatureSummary{
        bool known{};Count count{};
        std::array<std::array<double,3>,6> means{};
    };
    SignatureSummary signature(const Entry& e){
        SignatureSummary result;
        auto cmd=command(e,e.family==0?"dashboard-image-signature-appcontainer":e.family==1?"dashboard-video-signature-appcontainer":"dashboard-audio-signature-appcontainer");
        const auto runtime=runtime_key(cmd);if(runtime.isEmpty())return result;
        const auto key=QString::fromLatin1(hash_bytes((runtime+":signature-bound-v1:"+QString::number(e.family)+":"+e.sha).toUtf8()));
        auto proof=cache_->read("proofs",key);
        const auto validate=[&](const QJsonObject& o){
            if(o.value("source_sha256").toString()!=e.sha||!o.value("review_only").toBool()||o.value("mutation_authorized").toBool(true))return false;
            if(e.family==0){
                const auto rows=o.value("means").toArray();if(rows.size()!=6)return false;
                for(std::size_t i=0;i<6;++i){
                    const auto row=rows[static_cast<qsizetype>(i)].toArray();if(row.size()!=3)return false;
                    for(std::size_t j=0;j<3;++j)if(!fraction(row[static_cast<qsizetype>(j)],result.means[i][j]))return false;
                }
            }else{
                const auto count=o.value("count").toInteger(-1);if(count<=0||count>400000)return false;result.count=static_cast<Count>(count);
            }
            return true;
        };
        if(!validate(proof)){
            Locked lock;if(!locked(e,lock))return {};
            proof=QJsonDocument::fromJson(invoke(cmd.first(),cmd.mid(1))).object();
            if(!validate(proof))return {};
            cache_->put("proofs",key,proof);
        }
        result.known=true;return result;
    }
    // For RGB-grid RMS similarity >= .97, the Euclidean separation of
    // channel means is <= sqrt(3)*.03 (Jensen's inequality). Channel means
    // are invariant to quarter-turns. Crop comparisons permit one full grid
    // and one of six regions; index both orientations. This is an exact
    // necessary-condition filter, not a top-K ANN truncation.
    static constexpr double mean_cell=.055;
    static int mean_bin(double v){return qBound(0,static_cast<int>(std::floor(v/mean_cell)),18);}
    static int mean_key(int x,int y,int z){return (x*32+y)*32+z;}
    static int mean_key(const std::array<double,3>& v){return mean_key(mean_bin(v[0]),mean_bin(v[1]),mean_bin(v[2]));}
    void similarities(const std::vector<qsizetype>& reps){
        std::array<std::vector<qsizetype>,3> families;
        for(auto index:reps){const auto& e=entries_[static_cast<std::size_t>(index)];families[e.family].push_back(index);}
        for(const auto& f:families){const auto n=static_cast<Count>(f.size());state_.pairs_total+=n*(n?n-1:0)/2;}
        std::vector<qsizetype> parent(entries_.size());for(qsizetype i=0;i<static_cast<qsizetype>(parent.size());++i)parent[static_cast<std::size_t>(i)]=i;
        const auto find=[&](qsizetype i){while(parent[static_cast<std::size_t>(i)]!=i){parent[static_cast<std::size_t>(i)]=parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(i)])];i=parent[static_cast<std::size_t>(i)];}return i;};
        const auto compare=[&](qsizetype ai,qsizetype bi){
            if(!live())return false;
            const auto& a=entries_[static_cast<std::size_t>(ai)];const auto& b=entries_[static_cast<std::size_t>(bi)];
            auto cmd=command(a,a.family==0?"image-compare-appcontainer":a.family==1?"video-compare-appcontainer":"audio-compare-appcontainer");
            const auto runtime=runtime_key(cmd);bool matched=false,known=false;
            if(!runtime.isEmpty()){
                const auto key=QString::fromLatin1(hash_bytes((runtime+":pair-v1:"+QString::number(a.family)+":"+std::min(a.sha,b.sha)+":"+std::max(a.sha,b.sha)).toUtf8()));
                const auto cached=cache_->read("proofs",key);
                if(cached.value("matched").isBool()){known=true;matched=cached.value("matched").toBool();}
                else{
                    Locked x,y;if(locked(a,x)&&locked(b,y)){
                        cmd<<b.path;const auto out=invoke(cmd.first(),cmd.mid(1));
                        if(a.family==0){
                            const auto fields=out.trimmed().split(' ');bool ok=false;const double score=fields.isEmpty()?0:fields.first().toDouble(&ok);
                            known=fields.size()==6&&ok&&std::isfinite(score)&&score>=0&&score<=1;matched=known&&score>=.97;
                        }else{
                            const auto o=QJsonDocument::fromJson(out).object();double score{},left{},right{};
                            known=fraction(o.value("mean_similarity"),score)&&fraction(o.value("left_coverage"),left)&&fraction(o.value("right_coverage"),right);
                            matched=known&&score>=.97&&left>=.9&&right>=.9&&(a.family==1?o.value("dense_frames").toInteger()>=3:o.value("verified").toBool());
                        }
                        if(known)cache_->put("proofs",key,QJsonObject{{"matched",matched}});
                    }
                }
            }
            ++state_.pairs_checked;if(!known)++state_.pairs_unavailable;
            if(matched){
                parent[static_cast<std::size_t>(find(bi))]=find(ai);++state_.overall.similarity_edges;
                ++state_.volumes[a.drive].similarity_edges;if(a.drive!=b.drive)++state_.volumes[b.drive].similarity_edges;
            }
            publish("Comparing indexed same-family candidates");return true;
        };
        for(unsigned family=0;family<3;++family){
            const auto& f=families[family];if(f.size()<2)continue;
            std::vector<SignatureSummary> signatures;signatures.reserve(f.size());
            QHash<int,std::vector<std::size_t>> all_regions,full_regions;
            QMap<Count,std::vector<std::size_t>> counts;std::vector<std::size_t> unknown;
            for(std::size_t i=0;i<f.size();++i){
                if(!live())return;
                auto v=signature(entries_[static_cast<std::size_t>(f[i])]);signatures.push_back(v);
                if(!v.known)unknown.push_back(i);
                else if(family==0){
                    full_regions[mean_key(v.means[0])].push_back(i);
                    for(const auto& mean:v.means)all_regions[mean_key(mean)].push_back(i);
                }else counts[v.count].push_back(i);
                publish("Building native signature candidate index");
            }
            for(std::size_t i=0;i<f.size();++i){
                if(!live())return;
                const auto& v=signatures[i];QSet<qsizetype> candidates;
                const auto add=[&](std::size_t j){if(j>i)candidates.insert(static_cast<qsizetype>(j));};
                if(!v.known){for(std::size_t j=i+1;j<f.size();++j)add(j);}
                else{
                    for(auto j:unknown)add(j);
                    if(family==0){
                        const auto query=[&](const std::array<double,3>& mean,const QHash<int,std::vector<std::size_t>>& index){
                            const int a=mean_bin(mean[0]),b=mean_bin(mean[1]),c=mean_bin(mean[2]);
                            for(int x=qMax(0,a-1);x<=qMin(18,a+1);++x)for(int y=qMax(0,b-1);y<=qMin(18,b+1);++y)for(int z=qMax(0,c-1);z<=qMin(18,c+1);++z){
                                const auto found=index.constFind(mean_key(x,y,z));if(found!=index.cend())for(auto j:found.value())add(j);
                            }
                        };
                        query(v.means[0],all_regions);for(std::size_t region=1;region<v.means.size();++region)query(v.means[region],full_regions);
                    }else{
                        // Both native coverage fractions must be >= .9.
                        // A match count cannot exceed the smaller observation.
                        // Use an outward-rounded integer interval.
                        const auto low=v.count*9/10,high=v.count*10/9+1;
                        if(family!=1||v.count>=3)for(auto it=counts.lowerBound(low);it!=counts.end()&&it.key()<=high;++it)
                            if(family!=1||it.key()>=3)for(auto j:it.value())add(j);
                    }
                }
                const auto excluded=static_cast<Count>(f.size()-i-1)-static_cast<Count>(candidates.size());
                state_.pairs_filtered+=excluded;state_.pairs_checked+=excluded;
                auto sorted=candidates.values();std::sort(sorted.begin(),sorted.end());
                for(auto j:sorted)if(!compare(f[i],f[static_cast<std::size_t>(j)]))return;
            }
        }
        QMap<qsizetype,std::vector<qsizetype>> components;for(auto i:reps)components[find(i)].push_back(i);
        for(const auto& group:components)if(group.size()>1){
            ++state_.overall.similarity_clusters;QSet<QString> drives;
            for(auto i:group)drives.insert(entries_[static_cast<std::size_t>(i)].drive);
            for(const auto& drive:drives)++state_.volumes[drive].similarity_clusters;
        }
        state_.similarity_complete=state_.pairs_checked==state_.pairs_total&&!state_.pairs_unavailable&&state_.inventory_complete;
    }
public:
    Runner(QString generation,QJsonObject roots,QString bin,std::atomic_bool& stop,std::function<void(State)> notify):
        generation_(std::move(generation)),bin_(std::move(bin)),roots_(std::move(roots)),stop_(stop),notify_(std::move(notify)){}
    void run(){
        state_.running=true;
        try{
            const auto grant=quick_scan_authority::load();const auto approved=grant.value("roots").toObject();
            if(grant.value("generation").toString()!=generation_||roots_.isEmpty()){state_.error="Analysis authorization unavailable";publish("Analysis unavailable",true);return;}
            for(auto it=roots_.begin();it!=roots_.end();++it)if(approved.value(it.key())!=it.value()){state_.error="Analysis scope changed";publish("Analysis unavailable",true);return;}
            for(auto it=roots_.begin();it!=roots_.end();++it){const auto drive=it.key().left(3).toUpper();if(!state_.scanned_drives.contains(drive))state_.scanned_drives<<drive;}
            visual_model_.load(qEnvironmentVariable("MEDIA_DASHBOARD_VISUAL_MOS_MODEL"),qEnvironmentVariable("MEDIA_DASHBOARD_VISUAL_MOS_SHA256"),false);
            audio_model_.load(qEnvironmentVariable("MEDIA_DASHBOARD_AUDIO_MOS_MODEL"),qEnvironmentVariable("MEDIA_DASHBOARD_AUDIO_MOS_SHA256"),true);
            cache_=std::make_unique<Cache>(generation_);
            if(!cache_->begin()){state_.error="Private analysis index unavailable";publish("Analysis unavailable",true);return;}
            for(auto it=roots_.begin();it!=roots_.end();++it){
                if(!live()||limited_)break;
                Locked guard;if(!lock_chain(it.key(),it.value().toString(),it.key(),guard)){++state_.errors;continue;}
                const auto volume=quick_scan::identity_volume(it.value().toString());
                dashboard_journal_qt::Journal journal(it.key().left(3).toUpper(),volume);
                const auto initial=journal.cursor();dirty_directories_.reset();
                if(!initial)change_guards_.insert(it.key(),std::make_shared<dashboard_journal_qt::ChangeGuard>(it.key()));
                if(initial){
                    journal_starts_.insert(it.key(),*initial);journal_volumes_.insert(it.key(),volume);
                    const auto previous=dashboard_journal_qt::previous(cache_->previous_journal(it.key()),*initial);
                    if(previous)dirty_directories_=journal.changes(*previous,*initial,[this]{return live();});
                }
                walk(it.key(),it.key(),volume,0);
                if(quick_scan::root_identity(it.key())!=it.value().toString())++state_.errors;
                dirty_directories_.reset();
            }
            state_.inventory_complete=!limited_&&live()&&!state_.errors;
            state_.analysis_complete=state_.inventory_complete&&state_.overall.decoded==state_.overall.discovered;
            outliers();const auto reps=exact();publish("Verified exact content groups");
            if(live())similarities(reps);
            // Recheck the journal after all potentially long-running native
            // comparisons, not only after initial directory traversal.
            for(auto it=roots_.begin();it!=roots_.end()&&live();++it){
                if(quick_scan::root_identity(it.key())!=it.value().toString()){++state_.errors;continue;}
                if(!journal_starts_.contains(it.key())){
                    const auto guard=change_guards_.value(it.key());
                    if(!guard||!guard->unchanged())++state_.errors;
                    continue;
                }
                dashboard_journal_qt::Journal journal(it.key().left(3).toUpper(),journal_volumes_.value(it.key()));
                const auto end=journal.cursor();
                const auto changes=end?journal.changes(journal_starts_.value(it.key()),*end,[this]{return live();}):std::nullopt;
                if(!changes||changes->intersects(observed_ids_.value(it.key())))++state_.errors;
                else journal_anchors_.insert(it.key(),end->json());
            }
            state_.inventory_complete=state_.inventory_complete&&live()&&!state_.errors;
            state_.analysis_complete=state_.analysis_complete&&state_.inventory_complete;
            state_.similarity_complete=state_.similarity_complete&&state_.inventory_complete;
            cache_->finish(state_.inventory_complete,roots_.keys(),state_,journal_anchors_);
            publish(state_.inventory_complete&&state_.index_published&&state_.analysis_complete&&state_.similarity_complete?"Analysis complete":"Analysis incomplete / unavailable evidence",true);
        }catch(const std::exception&){state_.error="Media analysis failed";publish("Analysis failed",true);}
    }
};
#else
inline void purge(){}
#endif
class Controller{
    QThread* worker_{};std::atomic_bool stop_{false};
public:
    ~Controller(){cancel();}
    bool busy()const{return worker_&&worker_->isRunning();}
    void cancel(){stop_.store(true);if(worker_){worker_->wait();delete worker_;worker_=nullptr;}}
    bool start(QWidget* target,QString generation,QJsonObject roots,QString bin,std::function<void(State)> callback){
        if(busy())return false;cancel();stop_.store(false);
#ifdef Q_OS_WIN
        const QPointer<QWidget> context(target);
        worker_=QThread::create([this,context,generation,roots,bin,callback]{
            Runner runner(generation,roots,bin,stop_,[context,callback](State state){
                if(context)QMetaObject::invokeMethod(context.data(),[context,callback,state=std::move(state)]()mutable{if(context)callback(std::move(state));},Qt::QueuedConnection);
            });runner.run();
        });worker_->start();return true;
#else
        Q_UNUSED(target);Q_UNUSED(generation);Q_UNUSED(roots);Q_UNUSED(bin);Q_UNUSED(callback);return false;
#endif
    }
};
inline QWidget* panel(const State& state,const QString& drive,int tab,const std::function<void(int)>& changed,const std::function<void(const QString&)>& open_folder={}){
    auto* view=new QWidget;view->setObjectName("homeIntelligence");auto* layout=new QVBoxLayout(view);layout->setContentsMargins(0,0,0,0);
    const auto summary=drive.isEmpty()?state.overall:state.volumes.value(drive);
    auto* scope_label=new QLabel(state.scanned_drives.isEmpty()?QString("No content analysis"):QString("Analyzed scope: ")+state.scanned_drives.join(", ")+
        (state.running?" · in progress":state.inventory_complete?" · complete observed scope":" · partial"));layout->addWidget(scope_label);
    auto* coverage=new QLabel(QString("Indexed %1  ·  Hashed %2  ·  Decoded %3  ·  Reused %4  ·  Unavailable %5")
        .arg(count_text(summary.discovered),count_text(summary.hashed),count_text(summary.decoded),count_text(summary.reused),count_text(summary.unavailable)));
    coverage->setObjectName("intelligenceCoverage");layout->addWidget(coverage);
    auto* tabs=new QTabWidget;tabs->setObjectName("intelligenceTabs");
    const auto add=[&](const QString& title,const QStringList& dimensions,const QList<QPair<QString,QString>>& metrics={}){
        auto* page=new QWidget;auto* col=new QVBoxLayout(page);
        auto* grid=new QFormLayout;
        for(const auto& row:metrics)grid->addRow(row.first,new QLabel(row.second));col->addLayout(grid);
        auto* selector=new QComboBox;selector->addItems(dimensions);if(dimensions.isEmpty())selector->hide();col->addWidget(selector);
        auto* table=new QTableWidget(0,2);table->setHorizontalHeaderLabels({"Evidence","Files"});table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
        table->horizontalHeader()->setSectionResizeMode(1,QHeaderView::ResizeToContents);table->verticalHeader()->hide();table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionMode(QAbstractItemView::NoSelection);
        table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* nav=new QHBoxLayout;auto* previous=new QPushButton("Previous");auto* next=new QPushButton("Next");auto* position=new QLabel;nav->addWidget(previous);nav->addWidget(position,1,Qt::AlignCenter);nav->addWidget(next);
        col->addWidget(table,1);col->addLayout(nav);
        const auto data=summary.distributions;
        const auto offset=std::make_shared<int>(0);
        const auto render=[=]{
            const auto rows=data.value(selector->currentText());const auto count=static_cast<int>(rows.size());const auto pages=qMax(1,(count+5)/6);
            *offset=qBound(0,*offset,pages-1);table->setRowCount(0);int index=0;
            for(auto it=rows.begin();it!=rows.end();++it,++index)if(index>=*offset*6&&index<(*offset+1)*6){
                const auto row=table->rowCount();table->insertRow(row);table->setItem(row,0,new QTableWidgetItem(it.key()));table->setItem(row,1,new QTableWidgetItem(count_text(it.value())));
            }
            position->setText(QString::number(*offset+1)+" / "+QString::number(pages));previous->setEnabled(*offset>0);next->setEnabled(*offset+1<pages);
        };
        QObject::connect(selector,qOverload<int>(&QComboBox::currentIndexChanged),page,[=](int){*offset=0;render();});
        QObject::connect(previous,&QPushButton::clicked,page,[=]{--*offset;render();});QObject::connect(next,&QPushButton::clicked,page,[=]{++*offset;render();});render();
        tabs->addTab(page,title);
    };
    add("Quality",{"Calibrated quality","Calibration domain","Quality","Blur evidence","Noise evidence"},{{"Rating scope","Corpus-calibrated MOS estimate or explicit abstention; objective diagnostics independent"}});
    add("Media",{"Resolution","Source codec","Source depth","Duration estimate","Decoded audio duration","Audio rate","Audio channels"});
    add("HDR / Integrity",{"HDR transfer","HDR side data","Integrity","Container integrity","Stream integrity","Stream metadata","Metadata"});
    add("Redundancy",{},{{"Exact groups",count_text(summary.exact_groups)},{"Verified members",count_text(summary.duplicate_members)},
        {"Cross-volume groups",count_text(summary.cross_volume_groups)},{"Verified NTFS allocated candidates",bytes_text(summary.allocation_candidates)},
        {"Allocation unknown",count_text(summary.allocation_unknown)},{"Similarity candidate edges",count_text(summary.similarity_edges)},
        {"Candidate clusters",count_text(summary.similarity_clusters)}});
    add("Outliers",{"Size outliers"},{{"Method","Per-family log-size outer Tukey fence (3 IQR)"},{"Outlier files",count_text(summary.outlier_files)},{"Outlier bytes",bytes_text(summary.outlier_bytes)}});
    {
        auto* page=new QWidget;auto* col=new QVBoxLayout(page);
        auto* path=new QLabel;path->setTextInteractionFlags(Qt::TextSelectableByMouse);col->addWidget(path);
        auto* table=new QTableWidget(0,3);table->setHorizontalHeaderLabels({"Directory","Files","Media bytes"});
        table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);table->horizontalHeader()->setSectionResizeMode(1,QHeaderView::ResizeToContents);table->horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
        table->verticalHeader()->hide();table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);col->addWidget(table,1);
        auto* nav=new QHBoxLayout;auto* up=new QPushButton("Up");auto* previous=new QPushButton("Previous");auto* next=new QPushButton("Next");auto* open=new QPushButton("Open in Library");auto* position=new QLabel;
        nav->addWidget(up);nav->addWidget(previous);nav->addWidget(position,1,Qt::AlignCenter);nav->addWidget(next);nav->addWidget(open);col->addLayout(nav);
        auto current=std::make_shared<QString>();auto offset=std::make_shared<int>(0);
        const auto refresh=[=]{
            QStringList children;for(auto it=summary.parents.cbegin();it!=summary.parents.cend();++it)if(it.value()==*current)children<<it.key();
            std::sort(children.begin(),children.end(),[&](const QString& a,const QString& b){return summary.folders.value(a).bytes>summary.folders.value(b).bytes;});
            const auto pages=qMax(1,(static_cast<int>(children.size())+5)/6);*offset=qBound(0,*offset,pages-1);
            table->setRowCount(0);path->setText(current->isEmpty()?"Approved directories":*current);
            for(int i=*offset*6;i<qMin(static_cast<int>(children.size()),(*offset+1)*6);++i){
                const auto name=children[i];const auto counts=summary.folders.value(name);const auto row=table->rowCount();table->insertRow(row);
                auto* item=new QTableWidgetItem(current->isEmpty()?name:QFileInfo(name).fileName());item->setData(Qt::UserRole,name);table->setItem(row,0,item);
                table->setItem(row,1,new QTableWidgetItem(count_text(counts.files)));table->setItem(row,2,new QTableWidgetItem(bytes_text(counts.bytes)));
            }
            up->setEnabled(!current->isEmpty());open->setEnabled(!current->isEmpty()&&static_cast<bool>(open_folder));
            previous->setEnabled(*offset>0);next->setEnabled(*offset+1<pages);position->setText(QString::number(*offset+1)+" / "+QString::number(pages));
        };
        QObject::connect(table,&QTableWidget::cellDoubleClicked,page,[=](int row,int){if(auto* item=table->item(row,0)){*current=item->data(Qt::UserRole).toString();*offset=0;refresh();}});
        QObject::connect(up,&QPushButton::clicked,page,[=]{*current=summary.parents.value(*current);*offset=0;refresh();});
        QObject::connect(previous,&QPushButton::clicked,page,[=]{--*offset;refresh();});QObject::connect(next,&QPushButton::clicked,page,[=]{++*offset;refresh();});
        QObject::connect(open,&QPushButton::clicked,page,[=]{if(open_folder&&!current->isEmpty())open_folder(*current);});refresh();tabs->addTab(page,"Directories");
    }
    add("Scan",{},{{"Inventory",state.inventory_complete?"Complete scanned scope":"Partial / not indexed"},
        {"Reused content hashes",count_text(state.hash_reused)},{"Reused / enumerated directories",count_text(state.directories_reused)+" / "+count_text(state.directories_enumerated)},{"Index revision",state.index_published?"Committed":"Not published"},
        {"Added / changed",count_text(state.added)+" / "+count_text(state.changed)},{"Unchanged / removed",count_text(state.unchanged)+" / "+count_text(state.removed)},
        {"Excluded / errors",count_text(state.excluded)+" / "+count_text(state.errors)},{"Pair comparisons",count_text(state.pairs_checked)+" / "+count_text(state.pairs_total)},
        {"Proven non-candidates",count_text(state.pairs_filtered)},{"Unavailable pairs",count_text(state.pairs_unavailable)},{"Similarity coverage",state.similarity_complete?"Complete":"Partial / unavailable"}});
    tabs->setCurrentIndex(qBound(0,tab,tabs->count()-1));QObject::connect(tabs,&QTabWidget::currentChanged,view,[changed](int index){if(changed)changed(index);});
    layout->addWidget(tabs,1);return view;
}
}
