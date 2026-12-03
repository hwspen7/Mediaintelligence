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
#include <functional>
#include <algorithm>
#include <utility>
#ifdef MEDIA_AUDIO_PLAYBACK
#include "audio_preview.hpp"
#endif

class Window final : public QMainWindow {
    QWidget* panel_=new QWidget;
    QLineEdit *python_=new QLineEdit,*repo_=new QLineEdit,*bin_=new QLineEdit,
        *workspace_=new QLineEdit,*library_=new QLineEdit,*model_=new QLineEdit,
        *sha_=new QLineEdit,*quarantine_=new QLineEdit,*count_=new QLineEdit("0"),
        *tip_=new QLineEdit(QString(64,'0'));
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
    QLabel* task_state_=new QLabel("Ready");
    static QString path(QLineEdit* e){return QDir::cleanPath(e->text().trimmed());}
    QString exe(const QString& name)const{return QDir(path(bin_)).filePath(name+".exe");}
    void append(const QString& value){log_->appendPlainText(value);}
    void field(QFormLayout* form,const QString& title,QLineEdit* edit,bool directory){
        auto* row=new QWidget;auto* layout=new QHBoxLayout(row);
        layout->setContentsMargins(0,0,0,0);layout->addWidget(edit);
        auto* browse=new QPushButton("Browse");layout->addWidget(browse);
        connect(browse,&QPushButton::clicked,this,[this,edit,directory]{
            const auto selected=directory?QFileDialog::getExistingDirectory(this,"Select directory",edit->text()):
                QFileDialog::getOpenFileName(this,"Select file",edit->text());
            if(!selected.isEmpty())edit->setText(selected);
        });
        form->addRow(title,row);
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
    static QString evidence_hash(const QString& path){
        QFile f(path);
        if(!f.open(QIODevice::ReadOnly)||f.size()>qint64(512)*1024*1024)return {};
        QCryptographicHash h(QCryptographicHash::Sha256);
        if(!h.addData(&f))return {};
        return QString::fromLatin1(h.result().toHex());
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
            const auto preview_result=json(b);
            const int w=preview_result.value("width").toInt(),h=preview_result.value("height").toInt();
            const auto hex=preview_result.value("rgb_hex").toString().toLatin1();
            if(w<=0||h<=0||w>192||h>192||hex.size()!=w*h*6||preview_result.value("source_sha256").toString()!=expected){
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
        const auto receipt_result=json(bytes);
        if(!receipt_result.value("enrolled").toBool()||!receipt_result.contains("anchor_count")||!receipt_result.contains("anchor_tip")){
            append("Receipt enrollment not confirmed. Reconcile before retry.");return;
        }
        count_->setText(QString::number(receipt_result.value("anchor_count").toInteger()));
        tip_->setText(receipt_result.value("anchor_tip").toString());
        append("Retain anchor independently: "+count_->text()+" "+tip_->text());
    }
public:
    Window(){
        setWindowTitle("MediaIntelligence");
        resize(1280,850);
        setMinimumSize(900,620);
        panel_->setObjectName("desktopShell");
        setFont(QFont("Segoe UI",10));
        setStyleSheet(R"qss(
            QWidget#desktopShell, QStackedWidget#desktopPages { background: #f4f5f7; color: #202832; }
            QWidget#sidebar { background: #202a36; }
            QLabel#brand { color: #ffffff; font-size: 18px; font-weight: 600; }
            QLabel#brandSubtitle { color: #b8c3ce; font-size: 11px; }
            QListWidget#desktopNavigation { background: #202a36; color: #e7edf3; border: 0; outline: 0; }
            QListWidget#desktopNavigation::item { padding: 10px 9px; border-radius: 5px; margin: 2px 0; }
            QListWidget#desktopNavigation::item:hover { background: #303e4e; }
            QListWidget#desktopNavigation::item:selected { background: #405063; color: white; border-left: 3px solid #e05b55; }
            QListWidget#desktopNavigation::item:focus { border: 1px solid #a7c4e3; }
            QLabel#pageTitle { color: #202832; font-size: 25px; font-weight: 600; }
            QLabel#pageDescription, QLabel#mutedLabel { color: #596573; }
            QLabel#sectionTitle { color: #26313d; font-size: 15px; font-weight: 600; }
            QFrame#surface { background: white; border: 1px solid #dce1e7; border-radius: 8px; }
            QFrame#surface QLabel { background: transparent; }
            QScrollArea#settingsScroll { background: transparent; border: 0; }
            QWidget#settingsContent { background: #f4f5f7; }
            QGroupBox { background: white; border: 1px solid #dce1e7; border-radius: 7px; margin-top: 16px; padding: 13px 12px 12px; font-weight: 600; }
            QGroupBox::title { subcontrol-origin: margin; left: 12px; padding: 0 5px; color: #334150; }
            QPushButton { background: white; color: #273544; border: 1px solid #cbd3dc; border-radius: 5px; padding: 7px 14px; font-weight: 500; }
            QPushButton:hover { background: #eef2f6; border-color: #9aabbd; }
            QPushButton:pressed { background: #dde5ed; }
            QPushButton:focus { border: 2px solid #507aa5; }
            QPushButton:disabled { color: #89939e; background: #edf0f3; border-color: #e1e5e9; }
            QPushButton[role="primary"] { background: #b52f35; color: white; border-color: #b52f35; font-weight: 600; }
            QPushButton[role="primary"]:hover { background: #96252b; }
            QPushButton[role="primary"]:focus { border: 2px solid #507aa5; }
            QPushButton[role="primary"]:disabled { background: #e3c5c7; color: #72595a; border-color: #e3c5c7; }
            QLineEdit { background: white; color: #202832; border: 1px solid #cbd3dc; border-radius: 4px; padding: 7px; selection-background-color: #406d9a; }
            QLineEdit:focus { border: 2px solid #507aa5; }
            QTreeWidget { background: white; alternate-background-color: #f6f8fa; border: 1px solid #dce1e7; border-radius: 5px; }
            QTreeWidget::item { padding: 5px; }
            QTreeWidget::item:selected { background: #dce9f6; color: #20354c; }
            QHeaderView::section { background: #edf1f5; color: #344352; padding: 8px; border: 0; border-right: 1px solid #dce1e7; }
            QStatusBar { background: #ffffff; color: #425161; }
            QLabel#taskState { color: #425161; font-weight: 600; }
        )qss");
        auto* root=new QHBoxLayout(panel_);
        root->setContentsMargins(0,0,0,0);
        root->setSpacing(0);
        auto* sidebar=new QWidget;
        sidebar->setObjectName("sidebar");
        sidebar->setFixedWidth(220);
        auto* side_layout=new QVBoxLayout(sidebar);
        side_layout->setContentsMargins(14,24,14,18);
        side_layout->setSpacing(12);
        auto* heading=new QLabel("MediaIntelligence");
        heading->setObjectName("brand");
        side_layout->addWidget(heading);
        auto* subtitle=new QLabel("Local media workspace");
        subtitle->setObjectName("brandSubtitle");
        side_layout->addWidget(subtitle);
        side_layout->addSpacing(14);
        root->addWidget(sidebar);
        auto* work=new QWidget;
        auto* work_layout=new QVBoxLayout(work);
        work_layout->setContentsMargins(26,24,26,24);
        work_layout->setSpacing(0);
        root->addWidget(work,1);
        auto* navigation=new QListWidget;
        navigation->setObjectName("desktopNavigation");
        navigation->setAccessibleName("Desktop navigation");
        navigation->setSelectionMode(QAbstractItemView::SingleSelection);
        navigation->setIconSize(QSize(19,19));
        navigation->setSpacing(2);
        side_layout->addWidget(navigation,1);
        auto* pages=new QStackedWidget;
        pages->setObjectName("desktopPages");
        work_layout->addWidget(pages,1);
        connect(navigation,&QListWidget::currentRowChanged,pages,&QStackedWidget::setCurrentIndex);

        const auto page=[&](const QString& name,const QString& key,const QString& description,QStyle::StandardPixmap symbol){
            auto* widget=new QWidget;
            widget->setObjectName(key);
            auto* column=new QVBoxLayout(widget);
            column->setContentsMargins(0,0,0,0);
            column->setSpacing(14);
            auto* title=new QLabel(name);
            title->setObjectName("pageTitle");
            column->addWidget(title);
            auto* note=new QLabel(description);
            note->setWordWrap(true);
            note->setObjectName("pageDescription");
            column->addWidget(note);
            pages->addWidget(widget);
            navigation->addItem(new QListWidgetItem(style()->standardIcon(symbol),name));
            return column;
        };
        const auto section=[](QVBoxLayout* column,const QString& name){
            auto* group=new QGroupBox(name);
            auto* grid=new QGridLayout(group);
            grid->setColumnStretch(0,1);
            grid->setColumnStretch(1,1);
            column->addWidget(group);
            return grid;
        };
        const auto action=[](QGridLayout* grid,const QString& label,const QString& key,int row,int col){
            auto* button=new QPushButton(label);
            button->setObjectName(key);
            button->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);
            button->setMinimumHeight(36);
            grid->addWidget(button,row,col);
            return button;
        };

        const auto surface=[](QVBoxLayout* parent_layout,const QString& name){
            auto* frame=new QFrame;
            frame->setObjectName("surface");
            auto* column=new QVBoxLayout(frame);
            column->setContentsMargins(18,16,18,16);
            column->setSpacing(12);
            auto* label=new QLabel(name);
            label->setObjectName("sectionTitle");
            column->addWidget(label);
            parent_layout->addWidget(frame);
            return column;
        };
        const auto primary=[](QPushButton* button){button->setProperty("role","primary");};
        auto* home=page("Overview","overviewPage",
            "Find duplicate media, inspect evidence and manage files on this computer.",QStyle::SP_DesktopIcon);
        auto* welcome=surface(home,"Media library");
        auto* library_summary=new QLabel("No library selected");
        library_summary->setObjectName("librarySummary");
        library_summary->setTextFormat(Qt::PlainText);
        library_summary->setWordWrap(true);
        welcome->addWidget(library_summary);
        auto* setup_summary=new QLabel;
        setup_summary->setObjectName("setupSummary");
        setup_summary->setWordWrap(true);
        welcome->addWidget(setup_summary);
        auto* home_actions=new QHBoxLayout;
        auto* choose_library=new QPushButton("Choose library...");
        choose_library->setObjectName("chooseLibrary");
        primary(choose_library);
        home_actions->addWidget(choose_library);
        auto* open_settings=new QPushButton("Configure workspace");
        open_settings->setObjectName("openSettings");
        home_actions->addWidget(open_settings);
        home_actions->addStretch();
        welcome->addLayout(home_actions);
        auto* tools_panel=surface(home,"Media tools");
        const auto shortcut=[&](const QString& label,const QString& detail,const QString& key,int index,QStyle::StandardPixmap symbol){
            auto* row=new QHBoxLayout;
            auto* picture=new QLabel;
            picture->setPixmap(style()->standardIcon(symbol).pixmap(28,28));
            row->addWidget(picture);
            auto* words=new QVBoxLayout;
            auto* name=new QLabel(label);
            name->setObjectName("sectionTitle");
            words->addWidget(name);
            auto* description=new QLabel(detail);
            description->setObjectName("mutedLabel");
            description->setWordWrap(true);
            words->addWidget(description);
            row->addLayout(words,1);
            auto* open=new QPushButton("Open");
            open->setObjectName(key);
            row->addWidget(open);
            connect(open,&QPushButton::clicked,this,[navigation,index]{navigation->setCurrentRow(index);});
            tools_panel->addLayout(row);
        };
        shortcut("Duplicate review","Find matching files and compare evidence.","openDuplicateReview",1,QStyle::SP_FileDialogContentsView);
        shortcut("Image analysis","Inspect image quality and evidence heatmaps.","openImageAnalysis",2,QStyle::SP_FileIcon);
        shortcut("Audio analysis","Compare recordings and review audio quality.","openAudioAnalysis",3,QStyle::SP_MediaVolume);
        shortcut("File operations","Review reversible rename, archive and recovery actions.","openFileOperations",4,QStyle::SP_DirIcon);
        home->addStretch();

        auto* review=page("Duplicate Review","duplicateReviewPage",
            "Analyze a media library and inspect evidence before authorizing reversible file operations.",QStyle::SP_FileDialogContentsView);
        auto* review_actions=section(review,"Library evidence");
        auto* scan=action(review_actions,"Scan and review","scanLibrary",0,0);
        primary(scan);
        auto* reopen=action(review_actions,"Open review database","openReview",0,1);
        auto* pair=action(review_actions,"Compare previews","comparePreviews",1,0);
        auto* quality=action(review_actions,"Selected file quality","selectedQuality",1,1);
        auto* recommend=action(review_actions,"Keeper recommendations","keeperRecommendations",2,0);
        groups_->setObjectName("reviewGroups");
        groups_->setHeaderLabels({"Category","Group","Archive candidate","Keeper"});
        groups_->setSelectionMode(QAbstractItemView::SingleSelection);
        groups_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        groups_->setAlternatingRowColors(true);
        groups_->setUniformRowHeights(true);
        groups_->header()->setSectionResizeMode(QHeaderView::Interactive);
        groups_->header()->resizeSection(0,100);
        groups_->header()->resizeSection(1,80);
        groups_->header()->resizeSection(2,310);
        review->addWidget(groups_,1);
        auto* pagination=new QHBoxLayout;
        previous_->setObjectName("previousReviewPage");
        next_->setObjectName("nextReviewPage");
        pagination->addWidget(previous_);
        pagination->addWidget(page_label_);
        pagination->addWidget(next_);
        pagination->addStretch();
        review->addLayout(pagination);
        previous_->setEnabled(false);
        next_->setEnabled(false);
        connect(previous_,&QPushButton::clicked,this,[this]{page_offset_=std::max<qint64>(0,page_offset_-page_size_);load_groups();});
        connect(next_,&QPushButton::clicked,this,[this]{page_offset_+=page_size_;load_groups();});
        auto* review_transactions=section(review,"Explicit archive approval");
        auto* archive=action(review_transactions,"Review selected archive","archiveSelected",0,0);
        auto* batch_archive=action(review_transactions,"Archive exact group","archiveExactGroup",0,1);

        auto* image=page("Image Analysis","imageAnalysisPage",
            "Inspect verified image heatmaps, quality measurements, registered differences and optional model evidence.",QStyle::SP_FileIcon);
        auto* image_actions=section(image,"Image evidence");
        auto* maps=action(image_actions,"Image heatmaps","imageHeatmaps",0,0);
        primary(maps);
        auto* image_note=new QLabel("Analysis is read-only. Forensic scores and heatmaps do not establish authenticity.");
        image_note->setWordWrap(true);
        image->addWidget(image_note);
        image->addStretch();

        auto* audio=page("Audio Analysis","audioAnalysisPage",
            "Inspect native audio quality and transformed-excerpt matches without modifying source media.",QStyle::SP_MediaVolume);
        auto* audio_actions=section(audio,"Audio evidence");
        auto* audio_scan=action(audio_actions,"Audio library review","scanAudioLibrary",0,0);
        primary(audio_scan);
        auto* audio_open=action(audio_actions,"Audio evidence","openAudioEvidence",0,1);
        auto* audio_quality=action(audio_actions,"Audio quality","audioQuality",1,0);
#ifdef MEDIA_AUDIO_PLAYBACK
        auto* audition=action(audio_actions,"Audio A/B audition","audioAudition",1,1);
#endif
        audio->addStretch();

        auto* transactions=page("File Operations","fileOperationsPage",
            "Preview and explicitly approve supported file operations. Recovery requires verified transaction evidence.",QStyle::SP_DirIcon);
        auto* rename_actions=section(transactions,"Rename");
        auto* rename=action(rename_actions,"Batch rename","batchRename",0,0);
        primary(rename);
        auto* rename_undo=action(rename_actions,"Undo rename","undoRename",0,1);
        auto* recovery_actions=section(transactions,"Archive and recovery");
        auto* undo=action(recovery_actions,"Undo recorded archive","undoArchive",0,0);
        auto* status=action(recovery_actions,"Recovery status","recoveryStatus",0,1);
        auto* transfer_actions=section(transactions,"Cross-volume operations");
        auto* cross_plan=action(transfer_actions,"Cross-volume plan","crossVolumePlan",0,0);
        auto* cross_step=action(transfer_actions,"Cross-volume operation","crossVolumeOperation",0,1);
        transactions->addStretch();

        auto* setup=page("Settings","workspacePage",
            "Configure analysis assets, trusted executables and private storage.",QStyle::SP_FileDialogDetailedView);
        auto* setup_scroll=new QScrollArea;
        setup_scroll->setObjectName("settingsScroll");
        setup_scroll->setWidgetResizable(true);
        setup_scroll->setFrameShape(QFrame::NoFrame);
        auto* setup_content=new QWidget;
        setup_content->setObjectName("settingsContent");
        auto* setup_layout=new QVBoxLayout(setup_content);
        setup_layout->setContentsMargins(0,0,10,0);
        setup_layout->setSpacing(14);
        const auto make_form=[&](const QString& title){
            auto* section_layout=surface(setup_layout,title);
            auto* form=new QFormLayout;
            form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            form->setRowWrapPolicy(QFormLayout::WrapLongRows);
            form->setHorizontalSpacing(16);
            form->setVerticalSpacing(10);
            section_layout->addLayout(form);
            return form;
        };
        auto* assets=make_form("Library and analysis");
        field(assets,"Media library",library_,true);
        field(assets,"Primary ONNX model",model_,false);
        assets->addRow("Trusted model SHA-256",sha_);
        auto* storage=make_form("Private storage");
        field(storage,"Private workspace",workspace_,true);
        field(storage,"Private quarantine",quarantine_,true);
        auto* storage_actions=new QHBoxLayout;
        auto* init=new QPushButton("Initialize workspace");
        init->setObjectName("initializeWorkspace");
        auto* init_quarantine=new QPushButton("Initialize quarantine");
        init_quarantine->setObjectName("initializeQuarantine");
        storage_actions->addWidget(init);
        storage_actions->addWidget(init_quarantine);
        storage_actions->addStretch();
        storage->addRow(storage_actions);
        auto* environment=make_form("Runtime environment");
        field(environment,"Python executable",python_,false);
        field(environment,"Repository",repo_,true);
        field(environment,"Release binaries",bin_,true);
        auto* anchors=make_form("Transaction history anchors");
        anchors->addRow("History anchor count",count_);
        anchors->addRow("History anchor tip",tip_);
        auto* anchor_note=new QLabel("Retain transaction history anchors independently. Never reset an existing anchor to bypass recovery.");
        anchor_note->setWordWrap(true);
        anchors->addRow(anchor_note);
        setup_layout->addStretch();
        setup_scroll->setWidget(setup_content);
        setup->addWidget(setup_scroll,1);

        const auto refresh_summary=[this,library_summary,setup_summary]{
            library_summary->setText(library_->text().trimmed().isEmpty()?QString("No library selected"):QDir::toNativeSeparators(path(library_)));
            setup_summary->setText(config()?"Required paths and model digest format are present. Trust and storage are checked when running operations.":
                "Configuration required before starting a library review.");
        };
        for(auto* edit:{python_,repo_,bin_,workspace_,library_,model_,sha_})
            connect(edit,&QLineEdit::textChanged,this,refresh_summary);
        refresh_summary();
        connect(choose_library,&QPushButton::clicked,this,[this]{
            const auto selected=QFileDialog::getExistingDirectory(this,"Choose media library",library_->text());
            if(!selected.isEmpty())library_->setText(selected);
        });
        connect(open_settings,&QPushButton::clicked,this,[navigation]{navigation->setCurrentRow(5);});

        auto* diagnostics=new QDialog(this);
        diagnostics->setObjectName("diagnosticsDialog");
        diagnostics->setWindowTitle("Task details");
        diagnostics->resize(850,520);
        auto* diagnostics_layout=new QVBoxLayout(diagnostics);
        log_->setObjectName("activityLog");
        log_->setReadOnly(true);
        log_->setMaximumBlockCount(2000);
        diagnostics_layout->addWidget(log_,1);
        auto* close_details=new QDialogButtonBox(QDialogButtonBox::Close);
        diagnostics_layout->addWidget(close_details);
        connect(close_details,&QDialogButtonBox::rejected,diagnostics,&QDialog::hide);
        auto* details=new QPushButton("Task details");
        details->setObjectName("openTaskDetails");
        connect(details,&QPushButton::clicked,this,[diagnostics]{diagnostics->show();diagnostics->raise();diagnostics->activateWindow();});
        statusBar()->setSizeGripEnabled(false);
        task_state_->setObjectName("taskState");
        statusBar()->addWidget(task_state_,1);
        statusBar()->addPermanentWidget(details);
        navigation->setCurrentRow(0);
        connect(&task_timer_,&QTimer::timeout,this,[this]{task_state_->setText(QString("Running: %1 s").arg(task_clock_.elapsed()/1000));});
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
            output_+=process_.readAllStandardOutput();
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
                "--model-sha256",sha_->text(),"--output",out,"--mode","sparse"},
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
        connect(quality,&QPushButton::clicked,this,[this]{
            const auto* item=groups_->currentItem();if(!item)return;
            auto args=worker_args(item->data(0,Qt::UserRole).toString());
            if(args.isEmpty())return;
            args[0]+="-quality-appcontainer";
            start(exe("media_cli"),args,{});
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
            const auto source=QFileDialog::getOpenFileName(this,"Audio quality review",path(library_),"Audio (*.wav *.mp3 *.m4a);;Video (*.mp4 *.mov *.m4v)");
            if(source.isEmpty())return;
            auto args=worker_args("audio.mp4");if(args.isEmpty())return;
            args[0]="audio-quality-appcontainer";args[5]=source;
            start(exe("media_cli"),args,[this](const QByteArray& b){
                QDialog dialog(this);dialog.setWindowTitle("Native audio quality diagnostics");dialog.resize(740,560);
                auto* layout=new QVBoxLayout(&dialog);auto* output=new QPlainTextEdit;output->setReadOnly(true);
                output->setPlainText(QString::fromUtf8(QJsonDocument(json(b)).toJson(QJsonDocument::Indented)));layout->addWidget(output);dialog.exec();
            });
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
            const auto plan_result=json(raw);
            if(plan_result.value("schema").toInt()!=1||plan_result.value("mutation_authorized").toBool(true)||
                QFileInfo(plan_result.value("workspace").toString()).canonicalFilePath()!=QFileInfo(path(workspace_)).canonicalFilePath())return;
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
            const auto message="Source: "+plan_result.value("source").toString()+"\nDestination: "+plan_result.value("destination").toString()+
                "\nQuarantine: "+plan_result.value("quarantine").toString()+"\nPlan SHA-256: "+sha;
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
                    const auto batch_result=json(raw);
                    const auto entries=batch_result.value("entries").toArray();
                    if(batch_result.value("category").toString()!="exact"||entries.isEmpty()||entries.size()>1000)return;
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
            if(!item||!anchor()||quarantine_->text().trimmed().isEmpty()||
                QFileInfo(path(library_)).canonicalFilePath()!=QFileInfo(review_root_).canonicalFilePath())return;
            const auto src=item->data(0,Qt::UserRole).toString(),keep=item->data(1,Qt::UserRole).toString();
            const auto source_sha=item->data(2,Qt::UserRole).toString(),keeper_sha=item->data(3,Qt::UserRole).toString();
            const auto mode=item->text(0)=="exact"?QString("exact"):QString("visual-review");
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower();
            const QStringList common{path(workspace_),src,keep,path(quarantine_),id,mode};
            start(exe("media_archive_review"),QStringList{"preview"}+common,
                [this,common,id,src,keep,mode,source_sha,keeper_sha](const QByteArray& b){
                    const auto approval_result=json(b);const auto approval=approval_result.value("approval_sha256").toString();
                    if(approval.size()!=64||approval_result.value("source_sha256").toString()!=source_sha||
                        approval_result.value("keeper_sha256").toString()!=keeper_sha){append("Review evidence stale. Rescan before approval.");return;}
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
        auto* navigation=findChild<QListWidget*>("desktopNavigation");
        auto* pages=findChild<QStackedWidget*>("desktopPages");
        if(!navigation||!pages||navigation->count()!=6||pages->count()!=6||pages->currentIndex()!=0)return false;
        const QStringList page_names{"overviewPage","duplicateReviewPage","imageAnalysisPage","audioAnalysisPage","fileOperationsPage","workspacePage"};
        const QList<QStringList> action_names{
            {"chooseLibrary","openSettings","openDuplicateReview","openImageAnalysis","openAudioAnalysis","openFileOperations"},
            {"scanLibrary","openReview","comparePreviews","selectedQuality","keeperRecommendations","archiveSelected","archiveExactGroup"},
            {"imageHeatmaps"},
            {"scanAudioLibrary","openAudioEvidence","audioQuality"},
            {"batchRename","undoRename","undoArchive","recoveryStatus","crossVolumePlan","crossVolumeOperation"},
            {"initializeWorkspace","initializeQuarantine"}
        };
        for(int i=0;i<page_names.size();++i){
            navigation->setCurrentRow(i);
            auto* current=pages->currentWidget();
            if(!current||pages->currentIndex()!=i||current->objectName()!=page_names[i])return false;
            for(const auto& name:action_names[i])
                if(!current->findChild<QPushButton*>(name))return false;
        }
#ifdef MEDIA_AUDIO_PLAYBACK
        if(!pages->widget(3)->findChild<QPushButton*>("audioAudition"))return false;
#endif
        auto* diagnostics=findChild<QDialog*>("diagnosticsDialog");
        if(!pages->widget(1)->isAncestorOf(groups_)||!log_->isReadOnly()||panel_->isAncestorOf(log_)||
            !diagnostics||!diagnostics->isAncestorOf(log_)||diagnostics->isVisible())return false;
        navigation->setCurrentRow(0);
        pages->widget(0)->findChild<QPushButton*>("openSettings")->click();
        if(pages->currentIndex()!=5)return false;
        navigation->setCurrentRow(1);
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
                    q.exec("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT,sha TEXT)")&&
                    q.exec("CREATE TABLE grouped(category TEXT,representative INTEGER,member INTEGER)");
                if(built){
                    q.prepare("INSERT INTO metadata VALUES('library',?)");q.addBindValue(review_root_);built=q.exec();
                    for(int i=1;built&&i<=202;++i){
                        q.prepare("INSERT INTO file VALUES(?,?,?)");q.addBindValue(i);
                        q.addBindValue(QString("%1.png").arg(i));q.addBindValue(QString(64,'a'));built=q.exec();
                        if(built&&i>1){q.prepare("INSERT INTO grouped VALUES('exact',1,?)");q.addBindValue(i);built=q.exec();}
                    }
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(connection);
        if(!built)return false;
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
