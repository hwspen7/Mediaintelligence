#pragma once
#include <QSettings>
#include <QJsonObject>
#include <QJsonDocument>
#include <QDateTime>
#include <QUuid>
#include <QByteArray>
#include <QHash>
#include <QStringList>
#include <QCoreApplication>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <sddl.h>
#endif

namespace quick_scan_authority {
// This protects persisted preferences against other users and accidental
// modification, not against arbitrary code executing as the same user.
inline QString settings_application(){
#ifdef MEDIA_DASHBOARD_QUALIFICATION
    // A disposable qualification namespace is used only by explicit test
    // invocations and their normal restricted scan subprocesses.
    const auto args=QCoreApplication::arguments();
    if(args.contains("--dashboard-e2e")||args.contains("--quick-scan")||args.contains("--quick-scan-worker")){
        const auto id=qEnvironmentVariable("MEDIA_DASHBOARD_TEST_PROFILE");
        if(!QUuid(id).isNull()&&QUuid(id).toString(QUuid::WithoutBraces)==id)
            return "MediaIntelligenceQualification-"+id;
    }
#endif
    return "MediaIntelligence";
}
inline bool qualification_profile(){return settings_application().startsWith("MediaIntelligenceQualification-");}
struct Preferences final:QSettings{
    Preferences():QSettings(QSettings::NativeFormat,QSettings::UserScope,"MediaIntelligence",settings_application()){
        setFallbacksEnabled(false);
    }
};
inline Preferences preferences(){return Preferences();}
inline constexpr qsizetype max_request=32768;
inline constexpr qsizetype max_roots=16;
inline const QString grant_key="quickScan/protectedGrant";
inline const QString lease_key="quickScan/activeLease";
inline QByteArray protect(const QByteArray& input,bool encrypt){
#ifdef Q_OS_WIN
    if(input.isEmpty()||input.size()>max_request)return {};
    DATA_BLOB source{static_cast<DWORD>(input.size()),
        reinterpret_cast<BYTE*>(const_cast<char*>(input.constData()))},output{};
    const BOOL ok=encrypt?CryptProtectData(&source,L"MediaIntelligence Quick Scan",nullptr,nullptr,nullptr,
        CRYPTPROTECT_UI_FORBIDDEN,&output):CryptUnprotectData(&source,nullptr,nullptr,nullptr,nullptr,
        CRYPTPROTECT_UI_FORBIDDEN,&output);
    if(!ok)return {};
    QByteArray result;
    if(output.cbData<=static_cast<DWORD>(max_request))
        result=QByteArray(reinterpret_cast<const char*>(output.pbData),static_cast<qsizetype>(output.cbData));
    if(output.pbData){SecureZeroMemory(output.pbData,output.cbData);LocalFree(output.pbData);}
    return result;
#else
    Q_UNUSED(input);Q_UNUSED(encrypt);return {};
#endif
}
inline QJsonObject load(){
    auto prefs=preferences();prefs.sync();
    if(prefs.status()!=QSettings::NoError)return {};
    const auto blob=prefs.value(grant_key).toByteArray();
    const auto plain=protect(blob,false);
    const auto grant=QJsonDocument::fromJson(plain).object();
    if(grant.value("schema").toInt()!=1||QUuid(grant.value("generation").toString()).isNull()||
        !grant.value("roots").isObject()||(grant.contains("automatic")&&!grant.value("automatic").isBool())||
        (grant.contains("content_analysis")&&!grant.value("content_analysis").isBool()))return {};
    const auto roots=grant.value("roots").toObject();
    if(roots.isEmpty()||roots.size()>max_roots)return {};
    for(auto it=roots.begin();it!=roots.end();++it)
        if(it.key().isEmpty()||!it.value().isString()||it.value().toString().isEmpty())return {};
    return grant;
}
inline bool clear(){
    auto prefs=preferences();prefs.remove(grant_key);prefs.remove(lease_key);prefs.remove("quickScan/locations");prefs.remove("quickScan/protectedDashboardHistory");
    prefs.setValue("quickScan/configured",true);prefs.setValue("quickScan/autoPrompted",true);prefs.sync();
    for(const auto& key:prefs.allKeys())if(key.startsWith("quickScan/protectedDashboardHistory/",Qt::CaseInsensitive))return false;
    return prefs.status()==QSettings::NoError&&!prefs.contains(grant_key)&&!prefs.contains(lease_key);
}
inline bool automatic(const QJsonObject& grant){
    // Legacy manual grants never acquire automatic execution implicitly.
    return grant.value("automatic").isBool()&&grant.value("automatic").toBool()&&!grant.value("roots").toObject().isEmpty();
}
inline bool content_analysis(const QJsonObject& grant){
    return automatic(grant)&&grant.value("content_analysis").isBool()&&grant.value("content_analysis").toBool();
}
inline bool save(const QJsonObject& roots,bool automatic_scan=false,bool content=false){
    if(roots.isEmpty())return clear();
    if(roots.size()>max_roots)return false;
    for(auto it=roots.begin();it!=roots.end();++it)if(it.key().isEmpty()||it.value().toString().isEmpty())return false;
    const QJsonObject grant{{"schema",1},{"generation",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"roots",roots},{"automatic",automatic_scan},{"content_analysis",automatic_scan&&content}};
    const auto blob=protect(QJsonDocument(grant).toJson(QJsonDocument::Compact),true);
    if(blob.isEmpty())return false;
    auto prefs=preferences();prefs.remove("quickScan/locations");prefs.remove(lease_key);prefs.remove("quickScan/protectedDashboardHistory");prefs.setValue(grant_key,blob);
    prefs.setValue("quickScan/configured",true);prefs.setValue("quickScan/autoPrompted",true);prefs.sync();
    return prefs.status()==QSettings::NoError&&load()==grant;
}
inline bool active(const QString& generation){
    return !generation.isEmpty()&&load().value("generation").toString()==generation;
}
inline bool content_active(const QString& generation){
    const auto grant=load();return !generation.isEmpty()&&grant.value("generation").toString()==generation&&content_analysis(grant);
}
inline QJsonObject request(const QJsonObject& grant,const QStringList& roots){
    QJsonObject selected;
    const auto allowed=grant.value("roots").toObject();
    for(const auto& root:roots){
        if(!allowed.contains(root))return {};
        selected.insert(root,allowed.value(root));
    }
    if(selected.isEmpty())return {};
    return {{"schema",1},{"generation",grant.value("generation")},{"roots",selected},
        {"issued",QDateTime::currentMSecsSinceEpoch()},{"run_id",QUuid::createUuid().toString(QUuid::WithoutBraces)}};
}
inline bool authorized(const QJsonObject& request,const QJsonObject& grant){
    if(request.value("schema").toInt()!=1||grant.isEmpty()||QUuid(request.value("run_id").toString()).isNull()||
        request.value("generation").toString()!=grant.value("generation").toString()||
        !request.value("roots").isObject())return false;
    const auto issued=request.value("issued").toInteger(-1),now=QDateTime::currentMSecsSinceEpoch();
    if(issued<now-30000||issued>now+1000)return false;
    const auto selected=request.value("roots").toObject(),allowed=grant.value("roots").toObject();
    if(selected.isEmpty()||selected.size()>max_roots)return false;
    for(auto it=selected.begin();it!=selected.end();++it)
        if(!it.value().isString()||it.value().toString().isEmpty()||allowed.value(it.key())!=it.value())return false;
    return true;
}
inline QJsonObject lease(){
    auto prefs=preferences();prefs.sync();
    if(prefs.status()!=QSettings::NoError)return {};
    return QJsonDocument::fromJson(protect(prefs.value(lease_key).toByteArray(),false)).object();
}
inline bool write_lease(const QJsonObject& record){
    const auto blob=protect(QJsonDocument(record).toJson(QJsonDocument::Compact),true);
    if(blob.isEmpty())return false;
    auto prefs=preferences();prefs.setValue(lease_key,blob);prefs.sync();
    return prefs.status()==QSettings::NoError&&lease()==record;
}
inline bool issue(const QJsonObject& request){
    if(!authorized(request,load()))return false;
    return write_lease(QJsonObject{{"request",request},{"claimed",false}});
}
inline bool claim(const QJsonObject& request){
    // Caller holds the session-wide scanner mutex. Only a fresh, unclaimed
    // request issued by the consent UI may launch a scan.
    const auto record=lease();
    if(!authorized(request,load())||record.value("request").toObject()!=request||
        !record.value("claimed").isBool()||record.value("claimed").toBool())return false;
    return write_lease(QJsonObject{{"request",request},{"claimed",true}});
}
inline bool live(const QString& generation,const QString& run_id){
    const auto record=lease();
    const auto request=record.value("request").toObject();
    return !run_id.isEmpty()&&record.value("claimed").toBool()&&
        request.value("generation").toString()==generation&&request.value("run_id").toString()==run_id&&active(generation);
}
inline void release(const QString& run_id){
    if(run_id.isEmpty()||lease().value("request").toObject().value("run_id").toString()!=run_id)return;
    auto prefs=preferences();prefs.remove(lease_key);prefs.sync();
}
}
