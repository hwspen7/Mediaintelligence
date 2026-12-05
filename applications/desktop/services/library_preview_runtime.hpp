#pragma once
#include <QString>
#include <QStringList>
#include <QHash>

// Dedicated read-only browser runtime; does not alter analysis/transaction settings.
class LibraryPreviewRuntime {
public:
    QStringList command(const QString& source,bool video,const QString& configured_bin);
    QString error() const{return error_;}
private:
    QString workspace_,error_;
    struct Artifact {qint64 size{},modified{},created{};QString digest;};
    QHash<QString,Artifact> artifacts_;
};
