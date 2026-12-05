#include "../shell/main_window.hpp"

void Window::load_groups(){
        groups_->clear();previous_->setEnabled(false);next_->setEnabled(false);
        const QString name="review-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",name);
            db.setConnectOptions("QSQLITE_OPEN_READONLY");db.setDatabaseName(database_);
            if(!db.open())append("Cannot open review evidence: "+db.lastError().text());
            else{
                QSqlQuery status(db);
                if(!status.exec("SELECT value FROM metadata WHERE key='status'")||!status.next()||status.value(0).toString()!="complete")
                    append("Incomplete report: no archive selections enabled");
                else{
                    QSqlQuery origin(db);
                    if(!origin.exec("SELECT value FROM metadata WHERE key='library'")||!origin.next()||
                        QFileInfo(origin.value(0).toString()).canonicalFilePath()!=QFileInfo(review_root_).canonicalFilePath()){
                        append("Review library identity does not match the selected root.");db.close();
                    }else{
                    QSqlQuery query(db);
                    query.prepare("SELECT g.category,g.representative,f.path,k.path,f.sha,k.sha FROM grouped g JOIN file f ON f.id=g.member JOIN file k ON k.id=g.representative WHERE g.member<>g.representative ORDER BY g.category,g.representative,g.member LIMIT ? OFFSET ?");
                    query.addBindValue(page_size_+1);query.addBindValue(page_offset_);
                    if(!query.exec())
                        append(query.lastError().text());
                    else{
                        int n{};
                        while(query.next()){
                            if(n==page_size_){next_->setEnabled(true);break;}
                            ++n;
                            auto* row=new QTreeWidgetItem(groups_,QStringList{query.value(0).toString(),query.value(1).toString(),
                                query.value(2).toString(),query.value(3).toString()});
                            row->setData(0,Qt::UserRole,QDir(review_root_).filePath(query.value(2).toString()));
                            row->setData(1,Qt::UserRole,QDir(review_root_).filePath(query.value(3).toString()));
                            row->setData(2,Qt::UserRole,query.value(4).toString());row->setData(3,Qt::UserRole,query.value(5).toString());
                        }
                        previous_->setEnabled(page_offset_>0);
                        page_label_->setText(QString("Rows %1–%2").arg(n?page_offset_+1:0).arg(page_offset_+n));
                        append("Review entries loaded. Select an exact or near row; no automatic deletion.");
                    }
                    }
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(name);
        refresh_dashboard();
        refresh_overview_rows();
    }

bool Window::audio_page(const QString& database,const QString& library,qint64 offset,
        QList<QStringList>& rows,bool& more,QString& error){
        rows.clear();more=false;error.clear();
        const auto name="audio-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool ok=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",name);
            db.setConnectOptions("QSQLITE_OPEN_READONLY");db.setDatabaseName(database);
            if(!db.open())error=db.lastError().text();
            else{
                QSqlQuery q(db);
                if(!q.exec("SELECT value FROM metadata WHERE key='status'")||!q.next()||q.value(0).toString()!="complete")
                    error="Incomplete audio database";
                else if(!q.exec("SELECT value FROM metadata WHERE key='library'")||!q.next()||
                    QFileInfo(q.value(0).toString()).canonicalFilePath()!=QFileInfo(library).canonicalFilePath()||
                    QFileInfo(library).canonicalFilePath().isEmpty())error="Audio database library mismatch";
                else{
                    const bool complex=db.tables().contains("edit_edge");
                    QString sql="SELECT 'native',f.path,g.path,substr(e.evidence,1,16384) FROM edge e JOIN file f ON e.a=f.id JOIN file g ON e.b=g.id";
                    if(complex)sql+=" UNION ALL SELECT 'complex',f.path,g.path,substr(e.evidence,1,16384) FROM edit_edge e JOIN file f ON e.a=f.id JOIN file g ON e.b=g.id";
                    sql+=" ORDER BY 1,2,3 LIMIT ? OFFSET ?";
                    q.prepare(sql);q.addBindValue(page_size_+1);q.addBindValue(offset);
                    if(!q.exec())error=q.lastError().text();
                    else{
                        while(q.next()){
                            if(rows.size()==page_size_){more=true;break;}
                            rows.push_back({q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString()});
                        }
                        ok=true;
                    }
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(name);
        return ok;
    }

void Window::invalidate_review(){
        groups_->clear();database_.clear();previous_->setEnabled(false);next_->setEnabled(false);page_label_->clear();clear_dashboard();
        refresh_overview_rows();
    }

