#include <QtWidgets>
#include <QtSql>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QProcess>
#include <QRegularExpression>
#include <QDir>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QImage>
#include <QImageReader>
#include <QPixmap>
#include <QUuid>
#include <QTimer>
#include <QCloseEvent>
#include "sequence_review.hpp"
#include "analysis_review.hpp"
#include <functional>
#include <algorithm>
#include <utility>
#ifdef MEDIA_AUDIO_PLAYBACK
#include "audio_preview.hpp"
#endif

class Window final : public QMainWindow {
    QWidget* panel_=new QWidget;
    QFormLayout* form_=new QFormLayout;
    QLineEdit *python_=new QLineEdit,*repo_=new QLineEdit,*bin_=new QLineEdit,
        *workspace_=new QLineEdit,*library_=new QLineEdit,*model_=new QLineEdit,
        *sha_=new QLineEdit,*quarantine_=new QLineEdit,*count_=new QLineEdit("0"),
        *tip_=new QLineEdit(QString(64,'0'));
    QComboBox* model_dimensions_=new QComboBox;
    QTreeWidget* groups_=new QTreeWidget;
    QPlainTextEdit* log_=new QPlainTextEdit;
    QProcess process_;
    QByteArray output_;
    QString database_,review_root_;
    qint64 page_offset_{};
    static constexpr int page_size_=200;
    QPushButton *previous_=new QPushButton("Previous"),*next_=new QPushButton("Next");
    QLabel* page_label_=new QLabel;
    std::function<void(const QByteArray&)> completed_;
    bool output_overflow_{};
    QElapsedTimer task_clock_;
    QTimer task_timer_;
    QLabel* task_state_=new QLabel("Idle");
    static QString path(QLineEdit* e){return QDir::cleanPath(e->text().trimmed());}
    QString exe(const QString& name)const{return QDir(path(bin_)).filePath(name+".exe");}
    void append(const QString& value){log_->appendPlainText(value);}
    void field(const QString& title,QLineEdit* edit,bool directory){
        auto* row=new QWidget;auto* layout=new QHBoxLayout(row);
        layout->setContentsMargins(0,0,0,0);layout->addWidget(edit);
        auto* browse=new QPushButton("Browse");layout->addWidget(browse);
        connect(browse,&QPushButton::clicked,this,[this,edit,directory]{
            const auto selected=directory?QFileDialog::getExistingDirectory(this,"Select directory",edit->text()):
                QFileDialog::getOpenFileName(this,"Select file",edit->text());
            if(!selected.isEmpty())edit->setText(selected);
        });
        form_->addRow(title,row);
    }
    bool config()const{
        for(auto* e:{python_,repo_,bin_,workspace_,library_,model_})if(e->text().trimmed().isEmpty())return false;
        return QFileInfo(path(python_)).isFile()&&QFileInfo(path(model_)).isFile()&&
            QFileInfo(path(repo_)).isDir()&&QFileInfo(path(bin_)).isDir()&&QFileInfo(path(library_)).isDir()&&
            QRegularExpression("^[0-9a-f]{64}$").match(sha_->text()).hasMatch();
    }
    void start(const QString& program,const QStringList& args,std::function<void(const QByteArray&)> done){
        if(process_.state()!=QProcess::NotRunning)return;
        output_.clear();output_overflow_=false;completed_=std::move(done);panel_->setEnabled(false);
        append("Running "+program);
        task_clock_.restart();task_state_->setText("Running");task_timer_.start(1000);
        process_.setProgram(program);process_.setArguments(args);process_.start();
    }
    static QJsonObject json(const QByteArray& bytes){
        QJsonParseError error{};const auto doc=QJsonDocument::fromJson(bytes,&error);
        if(error.error!=QJsonParseError::NoError||!doc.isObject())return {};
        return doc.object();
    }
    void load_groups(){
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
    }
    static bool audio_page(const QString& database,const QString& library,qint64 offset,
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
    struct MatchRow {QString kind,left,right;double score{};QJsonObject evidence;};
    static bool match_page(const QString& database,const QString& library,qint64 offset,
        QList<MatchRow>& rows,bool& more,QString& error){
        rows.clear();more=false;error.clear();
        const auto connection="matches-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool ok=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
            db.setConnectOptions("QSQLITE_OPEN_READONLY");db.setDatabaseName(database);
            if(!db.open())error=db.lastError().text();
            else{
                QSqlQuery q(db);
                const auto root=QFileInfo(library).canonicalFilePath();
                if(!q.exec("SELECT value FROM metadata WHERE key='status'")||!q.next()||q.value(0).toString()!="complete")
                    error="Incomplete review database";
                else if(!q.exec("SELECT value FROM metadata WHERE key='library'")||!q.next()||root.isEmpty()||
                    QFileInfo(q.value(0).toString()).canonicalFilePath()!=root)
                    error="Review library mismatch";
                else{
                    q.prepare("SELECT e.kind,f.path,g.path,e.score,e.evidence,e.a,e.b,f.sha,g.sha FROM edge e JOIN file f ON f.id=e.a JOIN file g ON g.id=e.b ORDER BY e.a,e.b LIMIT ? OFFSET ?");
                    q.addBindValue(page_size_+1);q.addBindValue(offset);
                    if(!q.exec())error=q.lastError().text();
                    else{
                        ok=true;
                        while(q.next()){
                            if(rows.size()==page_size_){more=true;break;}
                            const auto kind=q.value(0).toString();
                            const auto raw=q.value(4).toByteArray();
                            const auto score=q.value(3).toDouble();
                            const auto e=json(raw);
                            const auto a=q.value(5).toLongLong(),b=q.value(6).toLongLong();
                            const auto left=e.value("catalog_left").toInteger(-1),right=e.value("catalog_right").toInteger(-1);
                            const auto path_a=q.value(1).toString(),path_b=q.value(2).toString();
                            if(raw.size()>1024*1024||e.isEmpty()||!std::isfinite(score)||score<0||score>1||
                                !analysis_review::digest(q.value(7).toString())||!analysis_review::digest(q.value(8).toString())||
                                QDir::isAbsolutePath(path_a)||QDir::isAbsolutePath(path_b)||
                                QDir::cleanPath(path_a).startsWith("../")||QDir::cleanPath(path_b).startsWith("../")||
                                (kind!="exact"&&!((left==a&&right==b)||(left==b&&right==a)))){
                                error="Invalid match evidence";ok=false;break;
                            }
                            auto record=e;
                            record.insert("catalog_file_a",path_a);
                            record.insert("catalog_file_b",path_b);
                            record.insert("catalog_sha256_a",q.value(7).toString());
                            record.insert("catalog_sha256_b",q.value(8).toString());
                            record.insert("catalog_kind",kind);
                            record.insert("catalog_score",score);
                            rows.push_back({kind,path_a,path_b,score,record});
                        }
                    }
                }
            }
        }
        QSqlDatabase::removeDatabase(connection);
        if(!ok){rows.clear();more=false;}
        return ok;
    }
    struct CatalogRow {QString path,media,sha;};
    static bool catalog_page(const QString& database,const QString& library,qint64 offset,
        const QString& media,QList<CatalogRow>& rows,bool& more,QString& error){
        rows.clear();more=false;error.clear();
        const auto connection="catalog-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool ok=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
            db.setConnectOptions("QSQLITE_OPEN_READONLY");db.setDatabaseName(database);
            if(!db.open())error=db.lastError().text();
            else{
                QSqlQuery q(db);const auto root=QFileInfo(library).canonicalFilePath();
                if(!q.exec("SELECT value FROM metadata WHERE key='status'")||!q.next()||q.value(0).toString()!="complete")
                    error="Incomplete review database";
                else if(!q.exec("SELECT value FROM metadata WHERE key='library'")||!q.next()||root.isEmpty()||
                    QFileInfo(q.value(0).toString()).canonicalFilePath()!=root)error="Review library mismatch";
                else{
                    q.prepare("SELECT path,media,sha FROM file WHERE (?='' OR media=?) ORDER BY id LIMIT ? OFFSET ?");
                    q.addBindValue(media);q.addBindValue(media);q.addBindValue(page_size_+1);q.addBindValue(offset);
                    if(!q.exec())error=q.lastError().text();
                    else{
                        ok=true;
                        while(q.next()){
                            if(rows.size()==page_size_){more=true;break;}
                            const auto p=q.value(0).toString(),m=q.value(1).toString(),sha=q.value(2).toString();
                            if(p.isEmpty()||QDir::isAbsolutePath(p)||QDir::cleanPath(p)==".."||
                                QDir::cleanPath(p).startsWith("../")||!analysis_review::digest(sha)||
                                (m!="image"&&m!="video")){
                                error="Invalid catalog entry";ok=false;break;
                            }
                            rows.push_back({p,m,sha});
                        }
                    }
                }
            }
        }
        QSqlDatabase::removeDatabase(connection);
        if(!ok){rows.clear();more=false;}
        return ok;
    }
    void show_catalog(){
        if(database_.isEmpty()){append("Open a completed media review first");return;}
        QDialog dialog(this);dialog.setWindowTitle("Library files");dialog.resize(860,580);
        auto* layout=new QVBoxLayout(&dialog);
        auto* filter=new QComboBox;filter->addItems({"All media","Images","Videos"});layout->addWidget(filter);
        auto* table=new QTableWidget;table->setColumnCount(3);table->setHorizontalHeaderLabels({"File","Media","SHA-256"});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        layout->addWidget(table,1);
        auto* controls=new QHBoxLayout;layout->addLayout(controls);
        auto* prev=new QPushButton("Previous");auto* next=new QPushButton("Next");auto* page=new QLabel;
        auto* analyze=new QPushButton("Analyze");analyze->setEnabled(false);
        controls->addWidget(prev);controls->addWidget(next);controls->addWidget(page);controls->addStretch();controls->addWidget(analyze);
        qint64 offset{};QList<CatalogRow> rows;CatalogRow selected;
        const auto load=[&]{
            bool more{};QString error;table->setRowCount(0);analyze->setEnabled(false);
            const QString media=filter->currentIndex()==1?"image":filter->currentIndex()==2?"video":"";
            if(!catalog_page(database_,review_root_,offset,media,rows,more,error)){
                page->setText(error);prev->setEnabled(false);next->setEnabled(false);return;
            }
            table->setRowCount(static_cast<int>(rows.size()));
            for(qsizetype i=0;i<rows.size();++i){
                const auto& r=rows[i];const QStringList cells{r.path,r.media,r.sha};
                for(int c=0;c<3;++c)table->setItem(static_cast<int>(i),c,new QTableWidgetItem(cells[c]));
            }
            prev->setEnabled(offset>0);next->setEnabled(more);
            page->setText(QString("Rows %1–%2").arg(rows.isEmpty()?0:offset+1).arg(offset+rows.size()));
        };
        const auto pick=[&]{
            const auto i=table->currentRow();if(i<0||i>=rows.size())return;
            selected=rows[i];dialog.accept();
        };
        connect(filter,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,[&](int){offset=0;load();});
        connect(prev,&QPushButton::clicked,&dialog,[&]{offset=std::max<qint64>(0,offset-page_size_);load();});
        connect(next,&QPushButton::clicked,&dialog,[&]{offset+=page_size_;load();});
        connect(analyze,&QPushButton::clicked,&dialog,pick);
        connect(table,&QTableWidget::cellDoubleClicked,&dialog,[&](int,int){pick();});
        connect(table,&QTableWidget::currentCellChanged,&dialog,[&](int row,int,int,int){analyze->setEnabled(row>=0&&row<rows.size());});
        load();
        if(dialog.exec()!=QDialog::Accepted||selected.path.isEmpty())return;
        const auto source=QDir(review_root_).filePath(selected.path);
        const auto root=QFileInfo(review_root_).canonicalFilePath();
        const auto canonical=QFileInfo(source).canonicalFilePath();
        const auto prefix=root.endsWith('/')?root:root+"/";
        if(root.isEmpty()||canonical.isEmpty()||!canonical.startsWith(prefix,Qt::CaseInsensitive)){
            append("Catalog source unavailable or outside the library");return;
        }
        inspect_quality(source,selected.sha);
    }
    void show_matches(){
        if(database_.isEmpty()){append("Open a completed media review first");return;}
        QDialog dialog(this);dialog.setWindowTitle("Match evidence");dialog.resize(960,620);
        auto* layout=new QVBoxLayout(&dialog);
        auto* table=new QTableWidget;table->setColumnCount(4);
        table->setHorizontalHeaderLabels({"Match type","File A","File B","Score"});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        layout->addWidget(table,1);
        auto* controls=new QHBoxLayout;layout->addLayout(controls);
        auto* prev=new QPushButton("Previous");auto* next=new QPushButton("Next");auto* page=new QLabel;
        auto* details=new QPushButton("Details");details->setEnabled(false);
        controls->addWidget(prev);controls->addWidget(next);controls->addWidget(page);controls->addStretch();controls->addWidget(details);
        qint64 offset{};QList<MatchRow> rows;
        const auto load=[&]{
            bool more{};QString error;
            table->setRowCount(0);details->setEnabled(false);
            if(!match_page(database_,review_root_,offset,rows,more,error)){
                page->setText(error);prev->setEnabled(false);next->setEnabled(false);return;
            }
            table->setRowCount(static_cast<int>(rows.size()));
            for(qsizetype i=0;i<rows.size();++i){
                const auto& r=rows[i];QString type=r.kind;
                if(type=="sequence_full_review")type="Complete sequence";
                else if(type=="sequence_candidate")type="Similar sequence";
                else if(type=="still_sequence_frame_candidate")type="Partial frame";
                else if(type=="exr_structured_candidate")type="EXR structure";
                else type=analysis_review::label(type);
                const QStringList cells{type,r.left,r.right,QString::number(r.score,'f',6)};
                for(int c=0;c<4;++c)table->setItem(static_cast<int>(i),c,new QTableWidgetItem(cells[c]));
            }
            prev->setEnabled(offset>0);next->setEnabled(more);
            page->setText(QString("Rows %1–%2").arg(rows.isEmpty()?0:offset+1).arg(offset+rows.size()));
        };
        const auto open=[&]{
            const auto i=table->currentRow();
            if(i<0||i>=rows.size())return;
            analysis_review::show(&dialog,"Recorded match evidence (read-only)",rows[i].evidence);
        };
        connect(prev,&QPushButton::clicked,&dialog,[&]{offset=std::max<qint64>(0,offset-page_size_);load();});
        connect(next,&QPushButton::clicked,&dialog,[&]{offset+=page_size_;load();});
        connect(details,&QPushButton::clicked,&dialog,open);
        connect(table,&QTableWidget::cellDoubleClicked,&dialog,[&](int,int){open();});
        connect(table,&QTableWidget::currentCellChanged,&dialog,[&](int row,int,int,int){details->setEnabled(row>=0&&row<rows.size());});
        load();dialog.exec();
    }
    static QString evidence_hash(const QString& path){
        QFile f(path);
        if(!f.open(QIODevice::ReadOnly)||f.size()>qint64(512)*1024*1024)return {};
        QCryptographicHash h(QCryptographicHash::Sha256);
        if(!h.addData(&f))return {};
        return QString::fromLatin1(h.result().toHex());
    }
    void inspect_quality(QString source,QString expected={},bool audio=false,bool all_frames=false){
        if(source.isEmpty())return;
        auto args=worker_args(audio?QString("audio.mp4"):source);
        if(args.isEmpty()){append("Analysis worker unavailable");return;}
        args[5]=source;
        if(audio)args[0]="audio-quality-appcontainer";
        else if(all_frames&&args[0]=="video")args[0]="video-quality-all-frames-appcontainer";
        else args[0]+="-quality-appcontainer";
        const auto before=evidence_hash(source);
        if(!expected.isEmpty()&&!before.isEmpty()&&before!=expected){append("Source changed; rescan before analysis");return;}
        if(expected.isEmpty())expected=before;
        start(exe("media_cli"),args,[this,source,expected](const QByteArray& b){
            const auto e=json(b);
            const auto sha=e.value("source_sha256").toString();
            // Large video/audio inputs use the fingerprint verified by the native worker.
            if(!analysis_review::accepted(e,sha)||(!expected.isEmpty()&&sha!=expected)){
                append("Analysis evidence invalid or source changed");return;
            }
            analysis_review::show(this,QFileInfo(source).fileName(),e);
        });
    }
    void show_image_maps(const QString& directory,const QString& expected){
        const QDir root(directory);
        QFile report(root.filePath("evidence.json"));
        if(!report.open(QIODevice::ReadOnly)||report.size()>8*1024*1024){append("Heatmap evidence unavailable");return;}
        const auto e=json(report.readAll());
        if(!e.value("complete").toBool()||e.value("source_sha256").toString()!=expected||
            !e.value("review_only").toBool()||e.value("mutation_authorized").toBool(true)){
            append("Heatmap evidence identity invalid");return;
        }
        QList<QJsonObject> records;QStringList names;
        const auto add=[&](const QString& prefix,const QJsonObject& group){
            for(auto it=group.begin();it!=group.end();++it){
                if(!it.value().isObject())continue;
                const auto row=it.value().toObject();const auto name=row.value("overlay").toString();
                if(!QRegularExpression("^[a-zA-Z0-9_-]+\\.png$").match(name).hasMatch())continue;
                const auto file=root.filePath(name);
                if(QFileInfo(file).isSymLink()||evidence_hash(file)!=row.value("overlay_sha256").toString()||
                    !QRegularExpression("^[0-9a-f]{64}$").match(row.value("overlay_sha256").toString()).hasMatch())continue;
                records.push_back(row);names.push_back(prefix+it.key());
            }
        };
        add("Quality / ",e.value("quality").toObject());
        const auto regions=e.value("registered").toArray();
        for(qsizetype i=0;i<regions.size();++i)add(QString("Region %1 / ").arg(i+1),regions[i].toObject());
        add("Forensics / ",e.value("forensics").toObject());
        add("Binary model / ",e.value("binary_forensics").toObject().value("maps").toObject());
        add("Dense localization / ",e.value("localization").toObject());
        if(records.isEmpty()){append("No verified heatmap overlays");return;}
        QDialog dialog(this);dialog.setWindowTitle("Image evidence heatmaps");dialog.resize(1050,800);
        auto* layout=new QVBoxLayout(&dialog);
        auto* choose=new QComboBox;choose->addItems(names);layout->addWidget(choose);
        auto* note=new QLabel;note->setWordWrap(true);layout->addWidget(note);
        auto* scroll=new QScrollArea;auto* picture=new QLabel;
        picture->setAlignment(Qt::AlignCenter);scroll->setWidget(picture);scroll->setWidgetResizable(true);
        layout->addWidget(scroll,1);
        auto* legend=new QLabel("Fixed TURBO scale: low (blue) to high (red); gray = unsupported. Scores are not authenticity proof.");
        legend->setWordWrap(true);layout->addWidget(legend);
        const auto load=[&](int i){
            if(i<0||i>=records.size())return;
            const auto row=records[i];const auto file=root.filePath(row.value("overlay").toString());
            if(evidence_hash(file)!=row.value("overlay_sha256").toString()){picture->clear();note->setText("Overlay changed");return;}
            QImageReader reader(file,"png");const auto size=reader.size();
            if(!size.isValid()||size.width()>1280||size.height()>1280){picture->clear();note->setText("Invalid overlay size");return;}
            const auto image=reader.read();
            if(image.isNull()){picture->clear();note->setText("Cannot load overlay");return;}
            picture->setPixmap(QPixmap::fromImage(image));
            const auto limits=row.value("display_limits").toArray();
            const auto units=row.value("units").toString();
            const auto range=limits.size()==2?QString(" [%1, %2]").arg(limits[0].toDouble()).arg(limits[1].toDouble()):QString{};
            note->setText(row.value("meaning").toString()+" | "+units+range+
                QString(" | Valid cells: %1/%2").arg(row.value("valid_cells").toInt()).arg(row.value("total_cells").toInt()));
        };
        connect(choose,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,load);load(0);dialog.exec();
    }
    void show_audio_database(const QString& database){
        QDialog dialog(this);dialog.setWindowTitle("Audio intelligence | read-only evidence");dialog.resize(940,620);
        auto* layout=new QVBoxLayout(&dialog);
        auto* note=new QLabel("Native and transformed-excerpt candidates. Review only; no archive or deletion authorization.");
        note->setWordWrap(true);layout->addWidget(note);
        auto* table=new QTableWidget;table->setColumnCount(3);table->setHorizontalHeaderLabels({"Channel","Source","Target"});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        layout->addWidget(table);
        auto* evidence=new QPlainTextEdit;evidence->setReadOnly(true);layout->addWidget(evidence);
        auto* actions=new QHBoxLayout;layout->addLayout(actions);
        auto* prev=new QPushButton("Previous");auto* next=new QPushButton("Next");auto* page=new QLabel;
        actions->addWidget(prev);actions->addWidget(next);actions->addWidget(page);actions->addStretch();
        qint64 offset{};QList<QStringList> rows;
        auto load=[&]{
            bool more{};QString error;
            table->setRowCount(0);evidence->clear();
            const bool ok=audio_page(database,path(library_),offset,rows,more,error);
            if(!ok){evidence->setPlainText(error);prev->setEnabled(false);next->setEnabled(false);return;}
            table->setRowCount(static_cast<int>(rows.size()));
            for(int i=0;i<rows.size();++i)for(int j=0;j<3;++j)table->setItem(i,j,new QTableWidgetItem(rows[i][j]));
            prev->setEnabled(offset>0);next->setEnabled(more);
            page->setText(QString("Rows %1–%2").arg(rows.isEmpty()?0:offset+1).arg(offset+rows.size()));
        };
        connect(prev,&QPushButton::clicked,&dialog,[&]{offset=std::max<qint64>(0,offset-page_size_);load();});
        connect(next,&QPushButton::clicked,&dialog,[&]{offset+=page_size_;load();});
        connect(table,&QTableWidget::currentCellChanged,&dialog,[&](int row,int,int,int){
            if(row>=0&&row<rows.size())evidence->setPlainText(rows[row][3]);
        });
        load();dialog.exec();
    }
    void invalidate_review(){
        groups_->clear();database_.clear();previous_->setEnabled(false);next_->setEnabled(false);page_label_->clear();
    }
    QStringList worker_args(const QString& source)const{
        const auto suffix=QFileInfo(source).suffix().toLower();
        const bool video=QStringList{"mp4","mkv","mov","m4v","webm","avi","wmv","mpeg","mpg","mts","m2ts","3gp"}.contains(suffix);
        const auto worker=exe(video?"media_video_worker":"media_bmp_worker");
        QFile file(worker);
        if(!file.open(QIODevice::ReadOnly)||file.size()<=0||file.size()>64*1024*1024)return {};
        const auto size=file.size();
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if(!hash.addData(&file)||file.size()!=size)return {};
        return {video?"video":"image",path(workspace_),worker,QString::number(size),QString::fromLatin1(hash.result().toHex()),source};
    }
    void preview_one(const QString& source,const QString& expected,std::function<void(QImage)> done){
        auto args=worker_args(source);
        if(args.isEmpty()){append("Worker unavailable");return;}
        args[0]+="-preview-appcontainer";
        start(exe("media_cli"),args,[this,expected,done=std::move(done)](const QByteArray& b){
            const auto data=json(b);
            const int w=data.value("width").toInt(),h=data.value("height").toInt();
            const auto hex=data.value("rgb_hex").toString().toLatin1();
            if(w<=0||h<=0||w>192||h>192||hex.size()!=w*h*6||data.value("source_sha256").toString()!=expected){
                append("Preview evidence changed or malformed");return;
            }
            const auto rgb=QByteArray::fromHex(hex);
            if(rgb.size()!=w*h*3)return;
            const QImage image(reinterpret_cast<const uchar*>(rgb.constData()),w,h,w*3,QImage::Format_RGB888);
            done(image.copy());
        });
    }
    void show_pair(const QImage& source,const QImage& keeper){
        QDialog dialog(this);dialog.setWindowTitle("Isolated media previews");auto* layout=new QVBoxLayout(&dialog);
        auto* row=new QHBoxLayout;layout->addLayout(row);
        for(const auto& entry:{std::pair{QString("Archive candidate"),source},std::pair{QString("Keeper"),keeper}}){
            auto* col=new QVBoxLayout;row->addLayout(col);col->addWidget(new QLabel(entry.first));
            auto* picture=new QLabel;
            picture->setPixmap(QPixmap::fromImage(entry.second).scaled(384,384,Qt::KeepAspectRatio,Qt::SmoothTransformation));
            col->addWidget(picture);
        }
        auto* note=new QLabel("Image thumbnails or first sampled video frames only. Not complete playback or duplicate authority.");
        note->setWordWrap(true);layout->addWidget(note);
        auto* close=new QPushButton("Close");layout->addWidget(close);connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);
        dialog.exec();
    }
    bool anchor()const{
        bool ok{};static_cast<void>(count_->text().toULongLong(&ok));
        return ok&&QRegularExpression("^[0-9a-f]{64}$").match(tip_->text()).hasMatch();
    }
    void update_anchor(const QByteArray& bytes){
        const auto data=json(bytes);
        if(!data.value("enrolled").toBool()||!data.contains("anchor_count")||!data.contains("anchor_tip")){
            append("Receipt enrollment not confirmed. Reconcile before retry.");return;
        }
        count_->setText(QString::number(data.value("anchor_count").toInteger()));
        tip_->setText(data.value("anchor_tip").toString());
        append("Retain anchor independently: "+count_->text()+" "+tip_->text());
    }
public:
    Window(){
        setWindowTitle("MediaIntelligence - review workspace");resize(1140,850);
        auto* root=new QVBoxLayout(panel_);
        auto* heading=new QLabel("MediaIntelligence | CPU media review");
        heading->setStyleSheet("font-size:22px;font-weight:600;padding:8px 0;");root->addWidget(heading);
        root->addLayout(form_);
        field("Python executable",python_,false);field("Repository",repo_,true);field("Release binaries",bin_,true);
        field("Private workspace",workspace_,true);field("Media library",library_,true);field("Primary ONNX",model_,false);
        form_->addRow("Trusted model SHA-256",sha_);
        model_dimensions_->addItems({"512","576","768","960"});model_dimensions_->setCurrentText("576");
        form_->addRow("Model output dimensions",model_dimensions_);field("Private quarantine",quarantine_,true);
        form_->addRow("History anchor count",count_);form_->addRow("History anchor tip",tip_);
        auto* actions=new QHBoxLayout;root->addLayout(actions);
        auto* init=new QPushButton("Initialize workspace");actions->addWidget(init);
        auto* init_quarantine=new QPushButton("Initialize quarantine");actions->addWidget(init_quarantine);
        auto* scan=new QPushButton("Scan and review");actions->addWidget(scan);
        auto* reopen=new QPushButton("Open review database");actions->addWidget(reopen);
        auto* archive=new QPushButton("Review selected archive");actions->addWidget(archive);
        auto* undo=new QPushButton("Undo recorded archive");actions->addWidget(undo);
        auto* inspect=new QHBoxLayout;root->addLayout(inspect);
        auto* pair=new QPushButton("Compare previews");inspect->addWidget(pair);
        auto* quality=new QPushButton("Analyze");inspect->addWidget(quality);
        auto* analysis_menu=new QMenu(quality);
        auto* selected_quality=analysis_menu->addAction("Selected media");
        auto* open_quality=analysis_menu->addAction("Open media...");
        auto* library_catalog=analysis_menu->addAction("Library files...");
        auto* video_quality=analysis_menu->addAction("All video frames...");
        auto* reference_quality=analysis_menu->addAction("Reference image quality...");
        quality->setMenu(analysis_menu);
        auto* maps=new QPushButton("Image heatmaps");inspect->addWidget(maps);
        auto* sequences=new QPushButton("Sequences");inspect->addWidget(sequences);
        auto* sequence_menu=new QMenu(sequences);
        auto* sequence_quality=sequence_menu->addAction("Native frame quality");
        auto* sequence_managed=sequence_menu->addAction("Color-managed frame quality");
        auto* match_evidence=sequence_menu->addAction("Library match evidence");
        auto* sequence_semantic=sequence_menu->addAction("Semantic comparison");
        sequences->setMenu(sequence_menu);
        auto* status=new QPushButton("Recovery status");inspect->addWidget(status);
        auto* audio_scan=new QPushButton("Audio library review");inspect->addWidget(audio_scan);
        auto* audio_open=new QPushButton("Audio evidence");inspect->addWidget(audio_open);
        auto* audio_quality=new QPushButton("Audio quality");inspect->addWidget(audio_quality);
#ifdef MEDIA_AUDIO_PLAYBACK
        auto* audition=new QPushButton("Audio A/B audition");inspect->addWidget(audition);
#endif
        auto* rename=new QPushButton("Batch rename");inspect->addWidget(rename);
        auto* rename_undo=new QPushButton("Undo rename");inspect->addWidget(rename_undo);
        auto* recommend=new QPushButton("Keeper recommendations");inspect->addWidget(recommend);
        auto* batch_archive=new QPushButton("Archive exact group");actions->addWidget(batch_archive);
        auto* cross_plan=new QPushButton("Cross-volume plan");inspect->addWidget(cross_plan);
        auto* cross_step=new QPushButton("Cross-volume operation");inspect->addWidget(cross_step);
        groups_->setHeaderLabels({"Category","Group","File","Representative"});
        archive->setEnabled(false);
        connect(groups_,&QTreeWidget::currentItemChanged,this,[archive,batch_archive](QTreeWidgetItem* item,QTreeWidgetItem*){
            archive->setEnabled(item&&analysis_review::archive_category(item->text(0)));
            batch_archive->setEnabled(item&&item->text(0)=="exact");
        });
        batch_archive->setEnabled(false);
        groups_->setSelectionMode(QAbstractItemView::SingleSelection);
        groups_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
        root->addWidget(task_state_);
        connect(&task_timer_,&QTimer::timeout,this,[this]{task_state_->setText(QString("Running: %1 s").arg(task_clock_.elapsed()/1000));});
        root->addWidget(groups_,3);
        auto* pagination=new QHBoxLayout;pagination->addWidget(previous_);pagination->addWidget(page_label_);pagination->addWidget(next_);root->addLayout(pagination);
        previous_->setEnabled(false);next_->setEnabled(false);
        connect(previous_,&QPushButton::clicked,this,[this]{page_offset_=std::max<qint64>(0,page_offset_-page_size_);load_groups();});
        connect(next_,&QPushButton::clicked,this,[this]{page_offset_+=page_size_;load_groups();});
        log_->setReadOnly(true);log_->setMaximumBlockCount(2000);root->addWidget(log_,1);
        setCentralWidget(panel_);
        connect(&process_,&QProcess::readyReadStandardOutput,this,[this]{
            const auto bytes=process_.readAllStandardOutput();
            if(output_.size()+bytes.size()>16*1024*1024){output_overflow_=true;process_.kill();return;}
            output_+=bytes;
        });
        connect(&process_,&QProcess::readyReadStandardError,this,[this]{
            append(QString::fromUtf8(process_.readAllStandardError()));
        });
        connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            append(process_.errorString());
            if(error==QProcess::FailedToStart){completed_={};panel_->setEnabled(true);task_timer_.stop();task_state_->setText("Failed to start");}
        });
        connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
            const auto tail=process_.readAllStandardOutput();
            if(output_.size()+tail.size()>16*1024*1024)output_overflow_=true;else output_+=tail;
            task_timer_.stop();task_state_->setText(QString("Finished: %1 s, exit %2").arg(task_clock_.elapsed()/1000).arg(code));
            panel_->setEnabled(true);auto done=std::move(completed_);completed_={};
            if(code!=0||status!=QProcess::NormalExit||output_overflow_){
                append("Task failed or output limit exceeded; no automatic replay. Exit "+QString::number(code));return;
            }
            append(QString::fromUtf8(output_.left(8192)));
            if(done)done(output_);
        });
        connect(init,&QPushButton::clicked,this,[this]{
            if(workspace_->text().trimmed().isEmpty()||bin_->text().trimmed().isEmpty())return;
            start(exe("media_cli"),{"workspace-init",path(workspace_)},{});
        });
        connect(init_quarantine,&QPushButton::clicked,this,[this]{
            if(quarantine_->text().trimmed().isEmpty()||bin_->text().trimmed().isEmpty())return;
            start(exe("media_archive_review"),{"init",path(quarantine_)},{});
        });
        connect(scan,&QPushButton::clicked,this,[this]{
            if(!config()){QMessageBox::warning(this,"Configuration","Set paths and trusted model digest.");return;}
            const auto out=QFileDialog::getSaveFileName(this,"New review database",{},"SQLite (*.sqlite)");
            if(out.isEmpty()||QFileInfo::exists(out))return;
            groups_->clear();database_=out;review_root_=path(library_);page_offset_=0;previous_->setEnabled(false);next_->setEnabled(false);
            const auto script=QDir(path(repo_)).filePath("intelligence/library_intelligence/scale_library_review.py");
            start(path(python_),{script,"--cli",exe("media_cli"),"--review",exe("media_library_review"),
                "--image-worker",exe("media_bmp_worker"),"--video-worker",exe("media_video_worker"),
                "--workspace",path(workspace_),"--library",path(library_),"--model",path(model_),
                "--model-sha256",sha_->text(),"--dimensions",model_dimensions_->currentText(),"--output",out,"--mode","sparse"},
                [this](const QByteArray& b){if(json(b).value("complete").toBool())load_groups();});
        });
        connect(reopen,&QPushButton::clicked,this,[this]{
            if(library_->text().trimmed().isEmpty())return;
            const auto selected=QFileDialog::getOpenFileName(this,"Open completed review",{},"SQLite (*.sqlite)");
            if(selected.isEmpty())return;
            database_=selected;review_root_=path(library_);page_offset_=0;load_groups();
        });
        connect(pair,&QPushButton::clicked,this,[this]{
            const auto* item=groups_->currentItem();if(!item)return;
            const auto src=item->data(0,Qt::UserRole).toString(),keep=item->data(1,Qt::UserRole).toString();
            const auto sha=item->data(2,Qt::UserRole).toString(),keep_sha=item->data(3,Qt::UserRole).toString();
            preview_one(src,sha,[this,keep,keep_sha](QImage first){
                preview_one(keep,keep_sha,[this,first=std::move(first)](QImage second){show_pair(first,second);});
            });
        });
        connect(selected_quality,&QAction::triggered,this,[this]{
            const auto* item=groups_->currentItem();if(!item)return;
            inspect_quality(item->data(0,Qt::UserRole).toString(),item->data(2,Qt::UserRole).toString());
        });
        connect(library_catalog,&QAction::triggered,this,[this]{show_catalog();});
        connect(open_quality,&QAction::triggered,this,[this]{
            const auto source=QFileDialog::getOpenFileName(this,"Analyze media",path(library_));
            if(source.isEmpty())return;
            const auto suffix=QFileInfo(source).suffix().toLower();
            const bool audio=QStringList{"wav","mp3","m4a","flac","aif","aiff","aifc","au","snd","caf","aac","ogg","oga","opus","alac","wma","ac3","eac3","dts","wv","ape","tta"}.contains(suffix);
            inspect_quality(source,{},audio);
        });
        connect(video_quality,&QAction::triggered,this,[this]{
            const auto source=QFileDialog::getOpenFileName(this,"Analyze all video frames",path(library_));
            if(!source.isEmpty())inspect_quality(source,{},false,true);
        });
        connect(reference_quality,&QAction::triggered,this,[this]{
            const auto left=QFileDialog::getOpenFileName(this,"Source image",path(library_));
            if(left.isEmpty())return;
            const auto right=QFileDialog::getOpenFileName(this,"Reference image",path(library_));
            if(right.isEmpty())return;
            const auto a=evidence_hash(left),b=evidence_hash(right);
            auto args=worker_args(left);
            if(a.isEmpty()||b.isEmpty()||args.isEmpty()||args[0]!="image"){append("Reference evidence unavailable");return;}
            args[0]="image-reference-quality-appcontainer";args<<right;
            start(exe("media_cli"),args,[this,a,b](const QByteArray& bytes){
                const auto e=json(bytes);
                if(!analysis_review::accepted(e,a)||e.value("right_sha256").toString()!=b){append("Reference evidence invalid");return;}
                analysis_review::show(this,"Reference image quality",e);
            });
        });
        connect(status,&QPushButton::clicked,this,[this]{
            if(!anchor())return;
            bool ok{};const auto id=QInputDialog::getText(this,"Recovery status","Request ID",QLineEdit::Normal,{},&ok);
            if(!ok||!QRegularExpression("^[0-9a-f]{32}$").match(id).hasMatch())return;
            start(exe("media_archive_review"),{"operation-status",path(workspace_),id,count_->text(),tip_->text()},{});
        });
        connect(audio_scan,&QPushButton::clicked,this,[this]{
            const auto args=worker_args("audio.mp4");
            if(args.isEmpty()||library_->text().trimmed().isEmpty()||repo_->text().trimmed().isEmpty()||python_->text().trimmed().isEmpty())return;
            const auto out=QFileDialog::getSaveFileName(this,"New audio review database",{},"SQLite (*.sqlite)");
            if(out.isEmpty()||QFileInfo::exists(out))return;
            start(path(python_),{QDir(path(repo_)).filePath("intelligence/audio_intelligence/scale_audio_review.py"),"--cli",exe("media_cli"),
                "--worker",args[2],"--worker-sha256",args[4],"--workspace",path(workspace_),"--library",path(library_),"--output",out,"--complex-edits"},
                [this,out](const QByteArray&){show_audio_database(out);});
        });
        connect(audio_open,&QPushButton::clicked,this,[this]{
            if(library_->text().trimmed().isEmpty())return;
            const auto db=QFileDialog::getOpenFileName(this,"Open completed audio evidence",{},"SQLite (*.sqlite)");
            if(!db.isEmpty())show_audio_database(db);
        });
#ifdef MEDIA_AUDIO_PLAYBACK
        connect(audition,&QPushButton::clicked,this,[this]{
            if(python_->text().trimmed().isEmpty()||repo_->text().trimmed().isEmpty())return;
            if(QMessageBox::question(this,"Trusted PCM only","Select trusted integer PCM WAV originals and derivatives, not unknown downloads. This creates a temporary PCM16 audition without modifying the input.",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
            const auto a=QFileDialog::getOpenFileName(this,"Original PCM WAV",path(library_),"WAV (*.wav)");
            if(a.isEmpty())return;
            const auto b=QFileDialog::getOpenFileName(this,"Enhanced PCM WAV",path(library_),"WAV (*.wav)");
            if(b.isEmpty())return;
            auto hash=[](const QString& file){
                QFile input(file);if(!input.open(QIODevice::ReadOnly)||input.size()>128*1024*1024)return QString{};
                QCryptographicHash h(QCryptographicHash::Sha256);if(!h.addData(&input))return QString{};
                return QString::fromLatin1(h.result().toHex());
            };
            const auto sa=hash(a),sb=hash(b);if(sa.isEmpty()||sb.isEmpty())return;
            auto temp=std::make_shared<QTemporaryDir>();if(!temp->isValid())return;
            const auto script=QDir(path(repo_)).filePath("intelligence/audio_intelligence/audio_preview.py");
            const auto pa=temp->filePath("a"),pb=temp->filePath("b");
            start(path(python_),{script,"--source",a,"--source-sha256",sa,"--output",pa,"--trusted-pcm"},
                [this,temp,script,b,sb,sa,pa,pb](const QByteArray&){
                    start(path(python_),{script,"--source",b,"--source-sha256",sb,"--output",pb,"--trusted-pcm"},
                        [this,temp,sa,sb,pa,pb](const QByteArray&){
                            audio_preview::Clip left,right;
                            if(!audio_preview::load(pa,sa,left)||!audio_preview::load(pb,sb,right)){append("Audition evidence invalid");return;}
                            audio_preview::show(this,std::move(left),std::move(right));
                        });
                });
        });
#endif
        const auto sequence_action=[this](bool semantic){
            if(bin_->text().trimmed().isEmpty()||workspace_->text().trimmed().isEmpty())return;
            const auto filter="Image sequences (*.gif *.png *.apng *.webp *.tif *.tiff *.jxl *.heic *.heif *.avif *.heics *.heifs *.avifs)";
            const auto source=QFileDialog::getOpenFileName(this,"Image sequence",path(library_),filter);
            if(source.isEmpty())return;
            const auto source_sha=evidence_hash(source);
            auto args=worker_args(source);
            if(source_sha.isEmpty()||args.isEmpty()||args[0]!="image"){append("Sequence source or worker unavailable");return;}
            if(!semantic){
                args[0]="image-sequence-analysis-jsonl-appcontainer";
                start(exe("media_cli"),args,[this,source_sha](const QByteArray& data){
                    sequence_review::Evidence evidence;
                    if(!sequence_review::parse(data,source_sha,{},{},evidence)){append("Sequence evidence invalid");return;}
                    sequence_review::show(this,evidence,false);
                });
                return;
            }
            const auto model=path(model_),model_sha=sha_->text();
            const auto size=QFileInfo(model).size();
            if(!sequence_review::digest(model_sha)||size<=0||size>128*1024*1024||evidence_hash(model)!=model_sha){
                append("Trusted ONNX model and matching digest required");return;
            }
            const auto reference=QFileDialog::getOpenFileName(this,"Reference sequence",path(library_),filter);
            if(reference.isEmpty())return;
            const auto reference_sha=evidence_hash(reference);if(reference_sha.isEmpty())return;
            const auto dimensions=model_dimensions_->currentText();
            const QStringList command{"--sequence-semantic",args[1],model,QString::number(size),model_sha,dimensions,"1",
                args[2],args[3],args[4],source,reference};
            start(exe("media_library_review"),command,[this,source_sha,reference_sha,model_sha](const QByteArray& data){
                sequence_review::Evidence evidence;
                if(!sequence_review::parse(data,source_sha,model_sha,reference_sha,evidence)){append("Semantic evidence invalid");return;}
                sequence_review::show(this,evidence,true);
            });
        };
        connect(sequence_quality,&QAction::triggered,this,[sequence_action]{sequence_action(false);});
        connect(sequence_managed,&QAction::triggered,this,[this]{
            const auto source=QFileDialog::getOpenFileName(this,"Sequence or multilayer image",path(library_));
            if(!source.isEmpty())inspect_quality(source);
        });
        connect(match_evidence,&QAction::triggered,this,[this]{show_matches();});
        connect(sequence_semantic,&QAction::triggered,this,[sequence_action]{sequence_action(true);});
        connect(maps,&QPushButton::clicked,this,[this]{
            if(python_->text().trimmed().isEmpty()||repo_->text().trimmed().isEmpty())return;
            const auto cli=exe("media_cli"),worker=exe("media_bmp_worker");
            const auto cli_sha=evidence_hash(cli),worker_sha=evidence_hash(worker);
            if(cli_sha.isEmpty()||worker_sha.isEmpty()||!QFileInfo(path(workspace_)).isDir()){
                append("Image heatmaps require a trusted native build and initialized workspace");return;
            }
            if(QMessageBox::question(this,"Native image analysis","Use the configured native AppContainer decoder and export read-only RGB8 evidence? This does not certify HDR or ICC color fidelity.",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
            const auto source=QFileDialog::getOpenFileName(this,"Image to analyze",path(library_),"Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp)");
            if(source.isEmpty())return;
            const auto sha=evidence_hash(source);if(sha.isEmpty()){append("Source hash unavailable");return;}
            auto outbase=QFileDialog::getExistingDirectory(this,"Select evidence export folder",path(workspace_));
            if(outbase.isEmpty())return;
            const auto out=QDir(outbase).filePath("image-evidence-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
            QStringList args{QDir(path(repo_)).filePath("intelligence/image_forensics/image_evidence_maps.py"),"--source",source,
                "--source-sha256",sha,"--output",out,"--native-cli",cli,"--native-cli-sha256",cli_sha,
                "--native-worker",worker,"--native-worker-sha256",worker_sha,"--native-workspace",path(workspace_)};
            if(QMessageBox::question(this,"Registered comparison","Compare against another trusted image?",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes){
                const auto other=QFileDialog::getOpenFileName(this,"Reference image",path(library_),"Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp)");
                if(other.isEmpty())return;
                const auto hash=evidence_hash(other);if(hash.isEmpty()){append("Reference hash unavailable");return;}
                args<<"--reference"<<other<<"--reference-sha256"<<hash;
            }
            if(QMessageBox::question(this,"Optional AI model","Use an explicitly approved Detectra binary model file?",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes){
                const auto model=QFileDialog::getOpenFileName(this,"Select model",{},"ONNX (*.onnx)");
                if(model.isEmpty())return;
                args<<"--binary-model"<<model;
            }
            if(QMessageBox::question(this,"Optional localization model","Use a separately approved dense manipulation score model and its manifest?",
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes){
                const auto model=QFileDialog::getOpenFileName(this,"Localization model",{},"ONNX (*.onnx)");
                if(model.isEmpty())return;
                const auto manifest=QFileDialog::getOpenFileName(this,"Localization manifest",{},"JSON (*.json)");
                if(manifest.isEmpty())return;
                const auto msha=evidence_hash(model),sha_manifest=evidence_hash(manifest);
                if(msha.isEmpty()||sha_manifest.isEmpty()){append("Localization asset hash unavailable");return;}
                args<<"--localization-model"<<model<<"--localization-model-sha256"<<msha
                    <<"--localization-manifest"<<manifest<<"--localization-manifest-sha256"<<sha_manifest;
            }
            start(path(python_),args,[this,out,sha](const QByteArray&){show_image_maps(out,sha);});
        });
        connect(audio_quality,&QPushButton::clicked,this,[this]{
            if(workspace_->text().trimmed().isEmpty())return;
            const auto source=QFileDialog::getOpenFileName(this,"Audio quality review",path(library_),"Audio (*.wav *.mp3 *.m4a *.flac *.aif *.aiff *.aifc *.au *.snd *.caf *.aac *.ogg *.oga *.opus *.alac *.wma *.ac3 *.eac3 *.dts *.wv *.ape *.tta);;Video (*.mp4 *.mov *.m4v *.mkv *.webm *.avi *.wmv *.mpg *.mpeg *.mts *.m2ts)");
            if(source.isEmpty())return;
            inspect_quality(source,{},true);
        });
        connect(cross_plan,&QPushButton::clicked,this,[this]{
            if(!config()||quarantine_->text().trimmed().isEmpty())return;
            const auto src=QFileDialog::getOpenFileName(this,"Original source file",path(library_));
            if(src.isEmpty())return;
            const auto dest=QFileDialog::getSaveFileName(this,"Destination file in initialized private target directory");
            if(dest.isEmpty()||QFileInfo::exists(dest))return;
            const auto proposal=QFileDialog::getSaveFileName(this,"New cross-volume plan",{},"JSON (*.json)");
            if(proposal.isEmpty()||QFileInfo::exists(proposal))return;
            start(path(python_),{QDir(path(repo_)).filePath("infrastructure/system_services/cross_volume_archive.py"),"--archive",exe("media_archive_review"),
                "plan","--workspace",path(workspace_),"--source",src,"--destination",dest,"--quarantine",path(quarantine_),
                "--output",proposal},[this,proposal](const QByteArray& b){append("Cross-volume plan: "+proposal+" "+QString::fromUtf8(b));});
        });
        connect(cross_step,&QPushButton::clicked,this,[this]{
            if(!config()||!anchor())return;
            const auto proposal=QFileDialog::getOpenFileName(this,"Open cross-volume plan",{},"JSON (*.json)");
            if(proposal.isEmpty())return;
            QFile plan_file(proposal);
            if(!plan_file.open(QIODevice::ReadOnly)||plan_file.size()>1024*1024)return;
            const auto raw=plan_file.readAll();plan_file.close();
            const auto data=json(raw);
            if(data.value("schema").toInt()!=1||data.value("mutation_authorized").toBool(true)||
                QFileInfo(data.value("workspace").toString()).canonicalFilePath()!=QFileInfo(path(workspace_)).canonicalFilePath())return;
            const auto sha=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());
            bool ok{};
            const auto stage=QInputDialog::getItem(this,"Cross-volume operation","Choose separate step",
                {"status","copy","relocate"},0,false,&ok);
            if(!ok)return;
            const QStringList prefix{QDir(path(repo_)).filePath("infrastructure/system_services/cross_volume_archive.py"),"--archive",exe("media_archive_review")};
            const QStringList common{"--plan",proposal,"--plan-sha256",sha};
            const QStringList anchors{"--anchor-count",count_->text(),"--anchor-tip",tip_->text()};
            if(stage=="status"){start(path(python_),prefix+QStringList{"status"}+common+anchors,{});return;}
            const auto receipt=proposal+"."+stage+".receipt.json";
            if(QFileInfo::exists(receipt)){append("Existing intent; inspect status before proceeding.");return;}
            const auto message="Source: "+data.value("source").toString()+"\nDestination: "+data.value("destination").toString()+
                "\nQuarantine: "+data.value("quarantine").toString()+"\nPlan SHA-256: "+sha;
            if(stage=="copy"){
                if(QMessageBox::question(this,"Approve verified copy",message+"\nCopy only; retain original.",
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                start(path(python_),prefix+QStringList{"copy"}+common+anchors+QStringList{"--receipt",receipt},
                    [this](const QByteArray& r){update_anchor(r);invalidate_review();});
                return;
            }
            start(path(python_),prefix+QStringList{"relocate-preview"}+common,
                [this,prefix,common,anchors,receipt,message](const QByteArray& b){
                    const auto approval=json(b).value("approval_sha256").toString();
                    if(approval.size()!=64)return;
                    if(QMessageBox::question(this,"Approve source quarantine",message+"\nVerified copy exists. Move original to reversible source-volume quarantine.\nApproval: "+approval,
                        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                    start(path(python_),prefix+QStringList{"relocate"}+common+anchors+
                        QStringList{"--receipt",receipt,"--approval-sha256",approval},
                        [this](const QByteArray& r){update_anchor(r);invalidate_review();});
                    invalidate_review();
                });
        });
        connect(batch_archive,&QPushButton::clicked,this,[this]{
            const auto* item=groups_->currentItem();
            if(!item||item->text(0)!="exact"||database_.isEmpty()||!config()||!anchor()||
                quarantine_->text().trimmed().isEmpty()||
                QFileInfo(path(library_)).canonicalFilePath()!=QFileInfo(review_root_).canonicalFilePath())return;
            const auto plan_path=QFileDialog::getSaveFileName(this,"New exact archive proposal",{},"JSON (*.json)");
            if(plan_path.isEmpty()||QFileInfo::exists(plan_path))return;
            const auto script=QDir(path(repo_)).filePath("intelligence/library_intelligence/archive_review_plan.py");
            const QStringList command{script,"--archive",exe("media_archive_review")};
            start(path(python_),command+QStringList{"preview","--database",database_,"--workspace",path(workspace_),
                "--quarantine",path(quarantine_),"--output",plan_path,"--category","exact","--group",item->text(1)},
                [this,command,plan_path](const QByteArray& b){
                    const auto sha=json(b).value("plan_sha256").toString();
                    QFile plan_file(plan_path);
                    if(sha.size()!=64||!plan_file.open(QIODevice::ReadOnly)||plan_file.size()>8*1024*1024)return;
                    const auto raw=plan_file.readAll();plan_file.close();
                    if(QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())!=sha)return;
                    const auto data=json(raw);
                    const auto entries=data.value("entries").toArray();
                    if(data.value("category").toString()!="exact"||entries.isEmpty()||entries.size()>1000)return;
                    QDialog dialog(this);dialog.setWindowTitle("Select exact duplicates for reversible archive");dialog.resize(950,500);
                    auto* layout=new QVBoxLayout(&dialog);auto* tree=new QTreeWidget;
                    tree->setHeaderLabels({"Archive candidate","Keeper"});layout->addWidget(tree);
                    for(const auto& value:entries){
                        const auto entry=value.toObject();
                        auto* row=new QTreeWidgetItem(tree,QStringList{entry.value("source").toString(),entry.value("keeper").toString()});
                        row->setData(0,Qt::UserRole,entry.value("id").toString());row->setCheckState(0,Qt::Unchecked);
                    }
                    auto* note=new QLabel("Select each file explicitly. No permanent deletion. Plan digest: "+sha);note->setWordWrap(true);layout->addWidget(note);
                    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);layout->addWidget(buttons);
                    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
                    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
                    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
                    if(dialog.exec()!=QDialog::Accepted)return;
                    QStringList selected;
                    for(int i=0;i<tree->topLevelItemCount();++i){
                        const auto* row=tree->topLevelItem(i);
                        if(row->checkState(0)==Qt::Checked)selected<<"--approve-id"<<row->data(0,Qt::UserRole).toString();
                    }
                    if(selected.isEmpty())return;
                    const auto progress=plan_path+".progress.jsonl";
                    if(QFileInfo::exists(progress))return;
                    start(path(python_),command+QStringList{"apply","--plan",plan_path,"--approve-plan-sha256",sha,
                        "--anchor-count",count_->text(),"--anchor-tip",tip_->text(),"--progress",progress}+selected,
                        [this,progress](const QByteArray& r){
                            const auto response=json(r);
                            if(response.value("complete").toBool()){
                                count_->setText(QString::number(response.value("anchor_count").toInteger()));
                                tip_->setText(response.value("anchor_tip").toString());
                                append("Retain updated anchor independently; progress log: "+progress);
                            }
                            invalidate_review();
                        });
                    // Even a partial failure may have mutated a selected file.
                    invalidate_review();
                });
        });
        connect(recommend,&QPushButton::clicked,this,[this]{
            if(database_.isEmpty()||!config())return;
            const auto out=QFileDialog::getSaveFileName(this,"New quality report",{},"JSON (*.json)");
            if(out.isEmpty()||QFileInfo::exists(out))return;
            start(path(python_),{QDir(path(repo_)).filePath("intelligence/perceptual_quality/quality_keeper_review.py"),"--database",database_,
                "--workspace",path(workspace_),"--cli",exe("media_cli"),"--image-worker",exe("media_bmp_worker"),
                "--video-worker",exe("media_video_worker"),"--output",out},[this,out](const QByteArray& b){
                    append("Recommendation-only report: "+out+" "+QString::fromUtf8(b));
                });
        });
        connect(rename,&QPushButton::clicked,this,[this]{
            if(!anchor()||workspace_->text().trimmed().isEmpty())return;
            auto files=QFileDialog::getOpenFileNames(this,"Select 1 to 64 files in one directory",path(library_));
            if(files.isEmpty()||files.size()>64)return;
            files.sort(Qt::CaseSensitive);
            bool ok{};
            const auto prefix=QInputDialog::getText(this,"Rename prefix","Prefix (number and original extension appended)",
                QLineEdit::Normal,"media_",&ok);
            if(!ok||prefix.isEmpty())return;
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower();
            const auto ws=path(workspace_);
            QStringList pairs;QString message;
            int ordinal=0;
            for(const auto& source:files){
                const auto suffix=QFileInfo(source).suffix();
                auto filename=prefix+QString("%1").arg(++ordinal,4,10,QChar('0'));
                if(!suffix.isEmpty())filename+="."+suffix;
                pairs<<source<<filename;message+=source+" → "+filename+"\n";
            }
            start(exe("media_archive_review"),QStringList{"rename-preview",ws,id}+pairs,
                [this,ws,id,pairs,message](const QByteArray& b){
                    const auto sha=json(b).value("approval_sha256").toString();
                    if(sha.size()!=64)return;
                    QDialog dialog(this);dialog.setWindowTitle("Explicit rename approval");
                    auto* layout=new QVBoxLayout(&dialog);
                    auto* plan=new QPlainTextEdit;plan->setReadOnly(true);plan->setPlainText(message);layout->addWidget(plan);
                    auto* label=new QLabel("Plan SHA-256: "+sha+"\nRequest ID: "+id);label->setWordWrap(true);layout->addWidget(label);
                    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);layout->addWidget(buttons);
                    buttons->button(QDialogButtonBox::Ok)->setText("Approve rename");
                    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
                    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
                    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
                    if(dialog.exec()!=QDialog::Accepted)return;
                    start(exe("media_archive_review"),QStringList{"rename-apply",ws,id,sha,count_->text(),tip_->text()}+pairs,
                        [this,id](const QByteArray& r){update_anchor(r);append("Rename request ID: "+id);invalidate_review();});
                });
        });
        connect(rename_undo,&QPushButton::clicked,this,[this]{
            if(!anchor())return;
            bool ok{};const auto prior=QInputDialog::getText(this,"Undo batch rename","Completed rename request ID",QLineEdit::Normal,{},&ok);
            if(!ok||!QRegularExpression("^[0-9a-f]{32}$").match(prior).hasMatch())return;
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower(),ws=path(workspace_);
            start(exe("media_archive_review"),{"rename-undo-preview",ws,prior,id},[this,ws,prior,id](const QByteArray& b){
                const auto sha=json(b).value("journal_sha256").toString();
                if(sha.size()!=64||QMessageBox::question(this,"Approve rename undo","Restore original filenames using verified journal?",
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                start(exe("media_archive_review"),{"rename-undo",ws,prior,id,sha,count_->text(),tip_->text()},
                    [this](const QByteArray& r){update_anchor(r);invalidate_review();});
            });
        });
        connect(archive,&QPushButton::clicked,this,[this]{
            auto* item=groups_->currentItem();
            if(!item||!analysis_review::archive_category(item->text(0))||!anchor()||quarantine_->text().trimmed().isEmpty()||
                QFileInfo(path(library_)).canonicalFilePath()!=QFileInfo(review_root_).canonicalFilePath())return;
            const auto src=item->data(0,Qt::UserRole).toString(),keep=item->data(1,Qt::UserRole).toString();
            const auto source_sha=item->data(2,Qt::UserRole).toString(),keeper_sha=item->data(3,Qt::UserRole).toString();
            const auto mode=item->text(0)=="exact"?QString("exact"):QString("visual-review");
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower();
            const QStringList common{path(workspace_),src,keep,path(quarantine_),id,mode};
            start(exe("media_archive_review"),QStringList{"preview"}+common,
                [this,common,id,src,keep,mode,source_sha,keeper_sha](const QByteArray& b){
                    const auto data=json(b);const auto approval=data.value("approval_sha256").toString();
                    if(approval.size()!=64||data.value("source_sha256").toString()!=source_sha||
                        data.value("keeper_sha256").toString()!=keeper_sha){append("Review evidence stale. Rescan before approval.");return;}
                    const auto message="Move to private quarantine (reversible).\nCandidate: "+src+"\nKeeper: "+keep+
                        "\nMode: "+mode+"\nApproval: "+approval+"\nRequest ID: "+id+
                        "\nConfirm only after reviewing both files. No permanent deletion.";
                    if(QMessageBox::question(this,"Explicit archive approval",message,QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                    start(exe("media_archive_review"),QStringList{"apply"}+common+QStringList{approval,count_->text(),tip_->text()},
                        [this,id](const QByteArray& r){update_anchor(r);append("Archive request ID: "+id);invalidate_review();});
                });
        });
        connect(undo,&QPushButton::clicked,this,[this]{
            if(!anchor())return;
            bool ok{};const auto prior=QInputDialog::getText(this,"Undo","Completed archive request ID",QLineEdit::Normal,{},&ok);
            if(!ok||!QRegularExpression("^[0-9a-f]{32}$").match(prior).hasMatch())return;
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower();
            const auto ws=path(workspace_);
            start(exe("media_archive_review"),{"undo-preview",ws,prior,id},[this,ws,prior,id](const QByteArray& b){
                const auto sha=json(b).value("journal_sha256").toString();if(sha.size()!=64)return;
                if(QMessageBox::question(this,"Approve undo","Restore archived source using verified journal "+sha+"?",
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                start(exe("media_archive_review"),{"undo",ws,prior,id,sha,count_->text(),tip_->text()},
                    [this](const QByteArray& r){update_anchor(r);invalidate_review();});
            });
        });
    }
    bool self_test(){
        {
            const QString sha(64,'a');
            const QJsonObject report{{"source_sha256",sha},{"review_only",true},{"complete",false},{"mutation_authorized",false}};
            if(!analysis_review::accepted(report,sha)||analysis_review::accepted(report,QString(64,'b'))||
                analysis_review::archive_category("sequence")||analysis_review::archive_category("still_sequence_frame_candidate")||!analysis_review::archive_category("exact"))return false;
            QJsonObject frame{{"schema",1},{"kind","frame"},{"index",0},{"width",2},{"height",1},
                {"rgba16le_sha256",sha},{"mean_alpha",1.},{"transparent_fraction",0.},{"duration",QJsonValue::Null},
                {"black_background",QJsonObject{{"mean_luma",.5},{"clipped_fraction",0.}}},
                {"white_background",QJsonObject{{"mean_luma",.5},{"clipped_fraction",0.}}}};
            QJsonObject footer{{"schema",1},{"kind","footer"},{"frames",1},{"complete",true},{"review_only",true},
                {"color_managed",false},{"source_sha256",sha}};
            const auto encode=[](const QJsonObject& v){return QJsonDocument(v).toJson(QJsonDocument::Compact)+"\n";};
            sequence_review::Evidence evidence;
            const auto data=encode(frame)+encode(footer);
            if(!sequence_review::parse(data,sha,{},{},evidence)||evidence.frames.size()!=1||
                sequence_review::parse(encode(frame),sha,{},{},evidence)||
                sequence_review::parse(data,QString(64,'b'),{},{},evidence)||
                sequence_review::parse(encode(frame)+data,sha,{},{},evidence))return false;
        }
        QTemporaryDir temp;
        if(!temp.isValid()||!QSqlDatabase::isDriverAvailable("QSQLITE"))return false;
        database_=temp.filePath("fixture.sqlite");review_root_=temp.path();library_->setText(review_root_);page_offset_=0;
        const auto connection=QUuid::createUuid().toString(QUuid::Id128);
        bool built=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(database_);
            if(db.open()){
                QSqlQuery q(db);
                built=q.exec("CREATE TABLE metadata(key TEXT,value TEXT)")&&
                    q.exec("INSERT INTO metadata VALUES('status','complete')")&&
                    q.exec("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT,sha TEXT,media TEXT)")&&
                    q.exec("CREATE TABLE grouped(category TEXT,representative INTEGER,member INTEGER)")&&
                    q.exec("CREATE TABLE edge(a INTEGER,b INTEGER,kind TEXT,score REAL,evidence TEXT)")&&
                    q.exec("INSERT INTO edge VALUES(1,2,'still_sequence_frame_candidate',0.95,'{\"catalog_left\":1,\"catalog_right\":2,\"still_sequence\":{\"full_file_match\":false}} ')");
                if(built){
                    q.prepare("INSERT INTO metadata VALUES('library',?)");q.addBindValue(review_root_);built=q.exec();
                    for(int i=1;built&&i<=202;++i){
                        q.prepare("INSERT INTO file VALUES(?,?,?,?)");q.addBindValue(i);
                        q.addBindValue(QString("%1.png").arg(i));q.addBindValue(QString(64,'a'));q.addBindValue("image");built=q.exec();
                        if(built&&i>1){q.prepare("INSERT INTO grouped VALUES('exact',1,?)");q.addBindValue(i);built=q.exec();}
                    }
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(connection);
        if(!built)return false;
        QList<MatchRow> match_rows;bool match_more{};QString match_error;
        if(!match_page(database_,review_root_,0,match_rows,match_more,match_error)||match_rows.size()!=1||match_more||
            match_rows.front().kind!="still_sequence_frame_candidate"||match_rows.front().evidence.value("still_sequence").toObject().value("full_file_match").toBool(true))return false;
        if(match_page(database_,temp.filePath("missing"),0,match_rows,match_more,match_error))return false;
        QList<CatalogRow> catalog_rows;bool catalog_more{};QString catalog_error;
        if(!catalog_page(database_,review_root_,0,"image",catalog_rows,catalog_more,catalog_error)||catalog_rows.size()!=200||!catalog_more||
            !catalog_page(database_,review_root_,200,"image",catalog_rows,catalog_more,catalog_error)||catalog_rows.size()!=2||catalog_more||
            !catalog_page(database_,review_root_,0,"video",catalog_rows,catalog_more,catalog_error)||!catalog_rows.isEmpty())return false;
        load_groups();
        if(groups_->topLevelItemCount()!=200||!next_->isEnabled()||previous_->isEnabled())return false;
        next_->click();
        if(groups_->topLevelItemCount()!=1||next_->isEnabled()||!previous_->isEnabled())return false;
        previous_->click();
        if(groups_->topLevelItemCount()!=200)return false;
        const auto original=review_root_;review_root_=temp.filePath("missing");load_groups();
        if(groups_->topLevelItemCount()!=0)return false;
        review_root_=original;load_groups();invalidate_review();
        if(groups_->topLevelItemCount()!=0||next_->isEnabled()||previous_->isEnabled())return false;
        const auto audio_db=temp.filePath("audio.sqlite");
        const auto audio_connection=QUuid::createUuid().toString(QUuid::Id128);
        bool audio_built=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",audio_connection);db.setDatabaseName(audio_db);
            if(db.open()){
                QSqlQuery q(db);
                audio_built=q.exec("CREATE TABLE metadata(key TEXT,value TEXT)")&&
                    q.exec("INSERT INTO metadata VALUES('status','complete')")&&
                    q.exec("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT)")&&
                    q.exec("INSERT INTO file VALUES(1,'a.wav'),(2,'b.wav')")&&
                    q.exec("CREATE TABLE edge(a INTEGER,b INTEGER,evidence TEXT)")&&
                    q.exec("INSERT INTO edge VALUES(1,2,'{}')")&&
                    q.exec("CREATE TABLE edit_edge(a INTEGER,b INTEGER,evidence TEXT)")&&
                    q.exec("INSERT INTO edit_edge VALUES(1,2,'{}')");
                if(audio_built){q.prepare("INSERT INTO metadata VALUES('library',?)");q.addBindValue(temp.path());audio_built=q.exec();}
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(audio_connection);
        QList<QStringList> rows;bool more{};QString error;
        return audio_built&&audio_page(audio_db,temp.path(),0,rows,more,error)&&rows.size()==2&&!more&&
            !audio_page(audio_db,temp.filePath("missing"),0,rows,more,error);
    }
protected:
    void closeEvent(QCloseEvent* event)override{
        if(process_.state()!=QProcess::NotRunning){
            append("Active task: close is disabled until completion; do not interrupt a mutation.");
            event->ignore();return;
        }
        QMainWindow::closeEvent(event);
    }
};
int main(int argc,char** argv){
    QApplication app(argc,argv);Window window;window.show();
    if(app.arguments().contains("--self-test"))QTimer::singleShot(0,&app,[&app,&window]{app.exit(window.self_test()?0:1);});
    else if(app.arguments().contains("--smoke"))QTimer::singleShot(0,&app,[&app]{app.quit();});
    return app.exec();
}
