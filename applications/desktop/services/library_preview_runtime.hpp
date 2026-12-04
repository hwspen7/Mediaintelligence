#pragma once
#include <QString>
#include <QStringList>

// Dedicated read-only browser runtime; does not alter analysis/transaction settings.
class LibraryPreviewRuntime {
public:
    QStringList command(const QString& source,bool video,const QString& configured_bin);
    QString error() const{return error_;}
private:
    QString workspace_,error_;
    bool attempted_{};
};
