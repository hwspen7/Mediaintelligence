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
inline QSettings preferences(){return QSettings("MediaIntelligence","MediaIntelligence");}
inline constexpr qsizetype max_request=32768;
inline const QString grant_key="quickScan/protectedGrant";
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
        !grant.value("roots").isObject())return {};
    const auto roots=grant.value("roots").toObject();
    if(roots.isEmpty()||roots.size()>4)return {};
    for(auto it=roots.begin();it!=roots.end();++it)
        if(it.key().isEmpty()||!it.value().isString()||it.value().toString().isEmpty())return {};
    return grant;
}
inline bool clear(){
    auto prefs=preferences();prefs.remove(grant_key);prefs.remove("quickScan/locations");
    prefs.setValue("quickScan/configured",true);prefs.sync();
    return prefs.status()==QSettings::NoError&&!prefs.contains(grant_key);
}
inline bool save(const QJsonObject& roots){
    if(roots.isEmpty())return clear();
    if(roots.size()>4)return false;
    for(auto it=roots.begin();it!=roots.end();++it)if(it.key().isEmpty()||it.value().toString().isEmpty())return false;
    const QJsonObject grant{{"schema",1},{"generation",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"roots",roots}};
    const auto blob=protect(QJsonDocument(grant).toJson(QJsonDocument::Compact),true);
    if(blob.isEmpty())return false;
    auto prefs=preferences();prefs.remove("quickScan/locations");prefs.setValue(grant_key,blob);
    prefs.setValue("quickScan/configured",true);prefs.sync();
    return prefs.status()==QSettings::NoError&&load()==grant;
}
inline bool active(const QString& generation){
    return !generation.isEmpty()&&load().value("generation").toString()==generation;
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
        {"issued",QDateTime::currentMSecsSinceEpoch()}};
}
inline bool authorized(const QJsonObject& request,const QJsonObject& grant){
    if(request.value("schema").toInt()!=1||grant.isEmpty()||
        request.value("generation").toString()!=grant.value("generation").toString()||
        !request.value("roots").isObject())return false;
    const auto issued=request.value("issued").toInteger(-1),now=QDateTime::currentMSecsSinceEpoch();
    if(issued<now-30000||issued>now+1000)return false;
    const auto selected=request.value("roots").toObject(),allowed=grant.value("roots").toObject();
    if(selected.isEmpty()||selected.size()>4)return false;
    for(auto it=selected.begin();it!=selected.end();++it)
        if(!it.value().isString()||it.value().toString().isEmpty()||allowed.value(it.key())!=it.value())return false;
    return true;
}
}
