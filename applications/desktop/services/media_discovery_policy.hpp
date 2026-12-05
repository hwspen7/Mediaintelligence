#pragma once
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QStringList>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace media_discovery_policy {
// Exact directory components only. Never reject media by filename hash,
// small dimensions, SVG/PNG extension or incidental substring.
inline bool excluded_directory(const QString& name){
    static const QSet<QString> names{
        "windows","windows.old","program files","program files (x86)","programdata",
        "system volume information","$recycle.bin","$windows.~bt","$windows.~ws","appdata",
        "application_desktop","development","node_modules",".git",".svn",".hg",
        ".venv","venv","__pycache__",".cache","cache","caches","code cache","gpucache",
        "shadercache","crashpad","browsercache",".npm",".pnpm-store",".gradle",
        ".m2",".nuget",".cargo",".rustup","conda","anaconda3","miniconda3",
        "site-packages","build","cmake-build-debug","cmake-build-release"
    };
    return names.contains(name.toCaseFolded());
}
#ifdef Q_OS_WIN
inline constexpr DWORD excluded_attributes=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_HIDDEN|
    FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_OFFLINE|0x00040000u|0x00400000u;
inline DWORD attributes(const QString& path){
    auto native=QDir::toNativeSeparators(QDir::cleanPath(path));
    if(native.startsWith(QStringLiteral("\\\\"))&&!native.startsWith(QStringLiteral("\\\\?\\")))
        native=QStringLiteral("\\\\?\\UNC\\")+native.mid(2);
    else if(native.size()>=3&&native.at(1)==QChar(':'))
        native=QStringLiteral("\\\\?\\")+native;
    return GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
}
#endif
inline bool excluded_entry(const QFileInfo& info){
    if(info.isSymLink()||info.isHidden())return true;
#ifdef Q_OS_WIN
    const auto flags=attributes(info.absoluteFilePath());
    return flags==INVALID_FILE_ATTRIBUTES||(flags&excluded_attributes)!=0;
#else
    return false;
#endif
}
// Library only: repository roots are usually software assets rather than
// personal collections. This check is made during directory discovery,
// not in the Home handle-based scanner or its authorization routines.
inline bool repository_directory(const QString& path){
    const auto git=QFileInfo(QDir(path).filePath(".git"));
    return git.exists()||git.isSymLink();
}
inline bool allowed_relative_path(const QString& root,const QString& candidate){
    const auto relative=QDir(root).relativeFilePath(candidate);
    if(QDir::isAbsolutePath(relative)||relative==".."||relative.startsWith("../"))return false;
    auto parts=relative.split('/',Qt::SkipEmptyParts);
    if(parts.isEmpty())return false;
    parts.removeLast();
    for(const auto& part:parts)if(excluded_directory(part))return false;
    return true;
}
}
