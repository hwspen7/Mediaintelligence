#include "runtime_check.hpp"

#include <QCoreApplication>
#include <QLibraryInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QDebug>
#include <cstdio>

bool desktop_runtime_check(){
    QString error;
    if(QString::fromLatin1(qVersion())!=QString::fromLatin1(QT_VERSION_STR))
        error="Qt runtime version differs from the build SDK";
    if(error.isEmpty()){
        const QString connection="desktop-runtime-check";
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
            db.setDatabaseName(":memory:");
            if(!db.open())error=db.lastError().text();
            else{
                QSqlQuery query(db);
                if(!query.exec("SELECT sqlite_version()")||!query.next())
                    error=query.lastError().text().isEmpty()?QString("SQLite version query failed"):query.lastError().text();
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(connection);
    }
    if(error.isEmpty())return true;
    const auto detail=QString("Desktop runtime check failed: %1\nBuilt with Qt %2; running Qt %3\nPlugin paths: %4\nSQL drivers: %5")
        .arg(error,QString::fromLatin1(QT_VERSION_STR),QString::fromLatin1(qVersion()),
             QCoreApplication::libraryPaths().join(" | "),QSqlDatabase::drivers().join(", "));
    qCritical().noquote()<<detail;
    std::fprintf(stderr,"%s\n",qPrintable(detail));
    std::fflush(stderr);
    return false;
}
