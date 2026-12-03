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
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QVariantAnimation>
#include <QLocale>
#include <QPointer>
#include <QUuid>
#include <QTimer>
#include <QCloseEvent>
#include <QWindow>
#include <functional>
#include <algorithm>
#include <utility>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#endif
#ifdef MEDIA_AUDIO_PLAYBACK
#include "audio_preview.hpp"
#endif

namespace {
enum class DesktopGlyph { Home, Duplicate, Image, Audio, Files, Settings, Folder, Arrow, Scan, Review, Compare, Video, Archive, Rename, Recovery };

class TitleBar final : public QFrame {
protected:
    void mousePressEvent(QMouseEvent* event) override {
        if(event->button()==Qt::LeftButton){
            if(auto* handle=window()->windowHandle();handle&&handle->startSystemMove()){
                event->accept();return;
            }
        }
        QFrame::mousePressEvent(event);
    }
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if(event->button()==Qt::LeftButton){
            if(window()->isMaximized())window()->showNormal();
            else window()->showMaximized();
            event->accept();return;
        }
        QFrame::mouseDoubleClickEvent(event);
    }
};

QIcon desktop_icon(DesktopGlyph glyph,const QColor& ink=QColor("#414b5b")){
    QPixmap canvas(64,64);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(64.0/24.0,64.0/24.0);
    QPen pen(ink,1.65,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    const auto line=[&](qreal x1,qreal y1,qreal x2,qreal y2){painter.drawLine(QPointF(x1,y1),QPointF(x2,y2));};
    const auto rect=[&](qreal x,qreal y,qreal w,qreal h){painter.drawRoundedRect(QRectF(x,y,w,h),2,2);};
    switch(glyph){
    case DesktopGlyph::Home:{
        QPainterPath outline;outline.moveTo(3,10);outline.lineTo(12,3);outline.lineTo(21,10);
        outline.lineTo(21,20);outline.lineTo(15,20);outline.lineTo(15,14);outline.lineTo(9,14);
        outline.lineTo(9,20);outline.lineTo(3,20);outline.closeSubpath();painter.drawPath(outline);break;
    }
    case DesktopGlyph::Duplicate:
        rect(8,7,12,14);painter.drawLine(QPointF(4,16),QPointF(4,5));line(4,5,15,5);break;
    case DesktopGlyph::Image:{
        rect(3,4,18,16);painter.drawEllipse(QPointF(8,9),1.6,1.6);
        QPainterPath peaks;peaks.moveTo(4,17);peaks.lineTo(10,12);peaks.lineTo(14,15);peaks.lineTo(17,11);peaks.lineTo(20,15);painter.drawPath(peaks);break;
    }
    case DesktopGlyph::Audio:
        line(3,10,3,14);line(7.5,6,7.5,18);line(12,3,12,21);line(16.5,7,16.5,17);line(21,10,21,14);break;
    case DesktopGlyph::Files:
        rect(4,3,12,16);line(8,8,12,8);line(8,12,12,12);line(19,7,19,21);line(19,21,8,21);break;
    case DesktopGlyph::Settings:
        line(4,6,20,6);line(4,12,20,12);line(4,18,20,18);
        painter.setBrush(Qt::white);painter.drawEllipse(QPointF(8,6),2,2);painter.drawEllipse(QPointF(16,12),2,2);painter.drawEllipse(QPointF(10,18),2,2);break;
    case DesktopGlyph::Folder:{
        QPainterPath folder;folder.moveTo(3,6);folder.lineTo(9,6);folder.lineTo(11,8);folder.lineTo(21,8);
        folder.lineTo(21,19);folder.lineTo(3,19);folder.closeSubpath();painter.drawPath(folder);break;
    }
    case DesktopGlyph::Arrow:
        line(5,12,19,12);line(14,7,19,12);line(14,17,19,12);break;
    case DesktopGlyph::Scan:
        line(3,8,3,3);line(3,3,8,3);line(16,3,21,3);line(21,3,21,8);
        line(3,16,3,21);line(3,21,8,21);line(16,21,21,21);line(21,16,21,21);
        line(3,12,21,12);break;
    case DesktopGlyph::Review:
        for(int i=0;i<3;++i){
            const qreal y=5.0+7.0*static_cast<qreal>(i);
            line(3,y,5,y+2);line(5,y+2,9,y-2);line(13,y,21,y);
        }
        break;
    case DesktopGlyph::Compare:
        rect(3,4,18,16);line(12,4,12,20);break;
    case DesktopGlyph::Video:
        rect(3,3,18,18);line(7,3,7,21);line(17,3,17,21);
        for(int y=8;y<=16;y+=4){line(3,y,7,y);line(17,y,21,y);}break;
    case DesktopGlyph::Archive:
        rect(3,4,18,5);rect(5,9,14,12);line(10,13,14,13);break;
    case DesktopGlyph::Rename:
        line(4,4,14,4);line(4,4,4,20);line(4,20,20,20);line(20,20,20,14);
        line(10,14,18,6);line(18,6,21,9);line(21,9,13,17);line(13,17,10,17);line(10,17,10,14);break;
    case DesktopGlyph::Recovery:
        painter.drawArc(QRectF(4,4,16,16),30*16,-300*16);line(4,3,4,9);line(4,9,10,9);
        line(12,7,12,12);line(12,12,16,12);break;
    }
    painter.end();
    canvas.setDevicePixelRatio(2.0);
    return QIcon(canvas);
}

// The chart paints only counts from a completed review; no illustrative data.
class MatchChart final : public QWidget {
    qint64 exact_{},near_{};
    bool available_{};
    qreal fraction_{1.0};
public:
    explicit MatchChart(QWidget* parent=nullptr):QWidget(parent){
        setMinimumHeight(174);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setAccessibleName("Exact and similar group counts");
    }
    void clear(){available_=false;exact_=0;near_=0;fraction_=1.0;setAccessibleDescription("No completed review");update();}
    void set_counts(qint64 exact_count,qint64 similar_count){
        exact_=exact_count;near_=similar_count;available_=true;fraction_=1.0;
        setAccessibleDescription(QString("Exact groups: %1; similar groups: %2").arg(exact_count).arg(similar_count));update();
    }
    void set_fraction(qreal value){fraction_=std::clamp<qreal>(value,0.0,1.0);update();}
    bool available()const{return available_;}
    qint64 exact()const{return exact_;}
    qint64 similar()const{return near_;}
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal left=12.0,right=static_cast<qreal>(width())-12.0;
        const qreal top=18.0,bottom=static_cast<qreal>(height())-35.0;
        const qreal plot_height=std::max<qreal>(1.0,bottom-top);
        const qreal plot_width=std::max<qreal>(1.0,right-left);
        const qint64 maximum=std::max<qint64>(1,std::max(exact_,near_));
        const QFontMetricsF metrics(font());
        for(int tick=0;tick<=3;++tick){
            const qreal y=bottom-plot_height*static_cast<qreal>(tick)/3.0;
            painter.setPen(QPen(QColor("#e8e3e1"),1.0,Qt::DashLine));
            painter.drawLine(QPointF(left,y),QPointF(right,y));
        }
        const qreal bar_width=std::min<qreal>(84.0,plot_width*0.20);
        const QList<qint64> counts{exact_,near_};
        const QStringList names{"Exact","Similar"};
        const QList<QColor> colors{QColor("#7a1113"),QColor("#c79a96")};
        for(int i=0;i<2;++i){
            const qreal center=left+plot_width*(i==0?0.30:0.70);
            if(available_){
                const qreal bar_height=std::max<qreal>(0.0,(plot_height-22.0)*static_cast<qreal>(counts[i])/static_cast<qreal>(maximum)*fraction_);
                if(bar_height>0.0){
                    painter.setPen(Qt::NoPen);painter.setBrush(colors[i]);
                    painter.drawRoundedRect(QRectF(center-bar_width/2.0,bottom-bar_height,bar_width,bar_height),4.0,4.0);
                }
                painter.setPen(QColor("#342c2d"));
                const auto value=QLocale().toString(counts[i]);
                painter.drawText(QRectF(center-plot_width/4.0,bottom-bar_height-metrics.height()-4.0,plot_width/2.0,metrics.height()),Qt::AlignCenter,value);
            }else{
                painter.setPen(QPen(QColor("#e6dfdd"),1.0,Qt::DashLine));painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(QRectF(center-bar_width/2.0,top+20.0,bar_width,std::max<qreal>(1.0,plot_height-20.0)),4.0,4.0);
            }
            painter.setPen(QColor("#625c5d"));
            painter.drawText(QRectF(center-plot_width/4.0,bottom+8.0,plot_width/2.0,22.0),Qt::AlignCenter,names[i]);
        }
    }
};
}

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
    QLabel* task_state_=new QLabel;
    QDialog* diagnostics_=nullptr;
    QList<QLabel*> dashboard_values_;
    MatchChart* dashboard_chart_=nullptr;
    QLabel* dashboard_source_=nullptr;
    QVariantAnimation* dashboard_animation_=nullptr;
    QListWidget* overview_queue_=new QListWidget;
    QComboBox* overview_filter_=new QComboBox;
    QToolButton* maximize_button_=nullptr;
    QLabel* selected_title_=new QLabel("No review open");
    QLabel* selected_candidate_=new QLabel;
    QLabel* selected_keeper_=new QLabel;
    QLabel* selected_hash_=new QLabel;
    QPushButton* overview_compare_=new QPushButton("Compare");
    QPushButton* overview_archive_=new QPushButton("Review archive");
    QPushButton* overview_previous_=new QPushButton("Previous");
    QPushButton* overview_next_=new QPushButton("Next");

    void update_overview_detail(){
        const auto* item=groups_->currentItem();
        const bool valid=item&&dashboard_source_&&dashboard_source_->text()=="Completed review";
        selected_title_->setText(valid?QFileInfo(item->text(2)).fileName():"No review open");
        selected_candidate_->setText(valid?QFileInfo(item->text(2)).fileName():QString());
        selected_keeper_->setText(valid?QFileInfo(item->text(3)).fileName():QString());
        const auto source_sha=valid?item->data(2,Qt::UserRole).toString():QString();
        const auto keeper_sha=valid?item->data(3,Qt::UserRole).toString():QString();
        selected_hash_->setText(valid?(QRegularExpression("^[0-9a-f]{64}$").match(source_sha).hasMatch()&&
            QRegularExpression("^[0-9a-f]{64}$").match(keeper_sha).hasMatch()?
            (source_sha==keeper_sha?"Matching":"Different"):"Unavailable"):QString());
        selected_candidate_->setToolTip(valid?item->data(0,Qt::UserRole).toString():QString());
        selected_keeper_->setToolTip(valid?item->data(1,Qt::UserRole).toString():QString());
        overview_compare_->setEnabled(valid);
        overview_archive_->setEnabled(valid);
        if(auto* button=findChild<QToolButton*>("commandCompare"))button->setEnabled(valid);
        if(auto* action=findChild<QAction*>("commandArchiveSelected"))action->setEnabled(valid);
        if(auto* action=findChild<QAction*>("commandArchiveExact"))action->setEnabled(valid&&item->text(0)=="exact");
        if(auto* action=findChild<QAction*>("commandKeeperAdvice"))
            action->setEnabled(dashboard_source_&&dashboard_source_->text()=="Completed review");
        if(auto* action=findChild<QAction*>("commandVideoCompare"))
            action->setEnabled(valid&&is_video(item->data(0,Qt::UserRole).toString())&&is_video(item->data(1,Qt::UserRole).toString()));
    }
    void refresh_overview_rows(){
        const QSignalBlocker blocked(overview_queue_);
        const auto old=groups_->currentItem();
        const int old_index=old?groups_->indexOfTopLevelItem(old):-1;
        overview_queue_->clear();
        const bool valid=dashboard_source_&&dashboard_source_->text()=="Completed review";
        if(valid){
            const int category=overview_filter_->currentIndex();
            for(int i=0;i<groups_->topLevelItemCount();++i){
                auto* row=groups_->topLevelItem(i);
                if((category==1&&row->text(0)!="exact")||(category==2&&row->text(0)!="near"))continue;
                auto* entry=new QListWidgetItem(desktop_icon(DesktopGlyph::Duplicate,QColor("#771719")),
                    QString("%1\n%2  ·  %3").arg(QFileInfo(row->text(2)).fileName(),
                        row->text(0)=="near"?"Similar":row->text(0),QFileInfo(row->text(3)).fileName()),overview_queue_);
                entry->setData(Qt::UserRole,i);
                entry->setSizeHint(QSize(0,61));
                entry->setToolTip(row->text(2)+"\n"+row->text(3));
                if(i==old_index)overview_queue_->setCurrentItem(entry);
            }
            if(overview_queue_->currentRow()<0&&overview_queue_->count()>0)overview_queue_->setCurrentRow(0);
        }
        if(auto* entry=overview_queue_->currentItem())groups_->setCurrentItem(groups_->topLevelItem(entry->data(Qt::UserRole).toInt()));
        else groups_->setCurrentItem(nullptr);
        overview_previous_->setEnabled(valid&&previous_->isEnabled());
        overview_next_->setEnabled(valid&&next_->isEnabled());
        if(auto* button=findChild<QPushButton*>("startDashboardReview"))button->setVisible(!valid);
        if(auto* button=findChild<QPushButton*>("openDashboardReview"))button->setVisible(!valid);
        update_overview_detail();
    }

    void clear_dashboard(){
        if(dashboard_animation_)dashboard_animation_->stop();
        for(auto* label:dashboard_values_)label->setText(QString::fromUtf8("\xE2\x80\x94"));
        if(dashboard_chart_)dashboard_chart_->clear();
        if(dashboard_source_)dashboard_source_->setText("No completed review");
    }
    void refresh_dashboard(){
        clear_dashboard();
        if(!dashboard_source_||database_.isEmpty()||review_root_.isEmpty()||library_->text().trimmed().isEmpty())return;
        const auto root=QFileInfo(path(library_)).canonicalFilePath();
        if(root.isEmpty()||root!=QFileInfo(review_root_).canonicalFilePath())return;
        const auto connection="dashboard-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        QJsonObject summary;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
            db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=100");
            db.setDatabaseName(database_);
            if(db.open()){
                QSqlQuery q(db);
                if(q.exec("SELECT value FROM metadata WHERE key='status'")&&q.next()&&q.value(0).toString()=="complete"&&
                   q.exec("SELECT value FROM metadata WHERE key='library'")&&q.next()&&
                   QFileInfo(q.value(0).toString()).canonicalFilePath()==root&&
                   q.exec("SELECT substr(value,1,262145) FROM metadata WHERE key='summary'")&&q.next()){
                    const auto bytes=q.value(0).toString().toUtf8();
                    if(bytes.size()<=262144)summary=json(bytes);
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(connection);
        if(!summary.value("complete").toBool()||!summary.value("review_only").toBool()||
            summary.value("mutation_authorized").toBool(true))return;
        const QStringList keys{"files","exact_groups","review_groups","edges"};
        QList<qint64> counts;
        for(const auto& key:keys){
            const auto field_value=summary.value(key);
            const auto count=field_value.toInteger(-1);
            if(!field_value.isDouble()||count<0||count>9007199254740991LL)return;
            counts.push_back(count);
        }
        if(counts[1]>counts[0]||counts[2]>counts[0])return;
        for(int i=0;i<4;++i)dashboard_values_[i]->setText(QLocale().toString(counts[i]));
        dashboard_source_->setText("Completed review");
        if(dashboard_chart_)dashboard_chart_->set_counts(counts[1],counts[2]);
        if(dashboard_animation_&&isVisible()&&!QApplication::arguments().contains("--self-test")){
            dashboard_chart_->set_fraction(0.0);
            dashboard_animation_->setStartValue(0.0);
            dashboard_animation_->setEndValue(1.0);
            dashboard_animation_->start();
        }
    }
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
        task_clock_.restart();task_state_->setText("Working...");task_state_->show();task_timer_.start(1000);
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
        refresh_dashboard();
        refresh_overview_rows();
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
        groups_->clear();database_.clear();previous_->setEnabled(false);next_->setEnabled(false);page_label_->clear();clear_dashboard();
        refresh_overview_rows();
    }
    static bool is_video(const QString& source){
        const auto suffix=QFileInfo(source).suffix().toLower();
        return QStringList{"mp4","mkv","mov","m4v","webm","avi","wmv","mpeg","mpg","mts","m2ts","3gp"}.contains(suffix);
    }
    QStringList worker_args(const QString& source)const{
        const bool video=is_video(source);
        const auto worker=exe(video?"media_video_worker":"media_bmp_worker");
        QFile file(worker);
        if(!file.open(QIODevice::ReadOnly)||file.size()<=0||file.size()>64*1024*1024)return {};
        const auto size=file.size();
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if(!hash.addData(&file)||file.size()!=size)return {};
        return {video?"video":"image",path(workspace_),worker,QString::number(size),QString::fromLatin1(hash.result().toHex()),source};
    }
    void inspect_quality(bool video){
        if(process_.state()!=QProcess::NotRunning)return;
        if(workspace_->text().trimmed().isEmpty()||bin_->text().trimmed().isEmpty()||
            !QFileInfo(path(workspace_)).isDir()||!QFileInfo(exe("media_cli")).isFile()){
            QMessageBox::warning(this,"Configuration","Configure the native runtime and private workspace first.");return;
        }
        const auto source=QFileDialog::getOpenFileName(this,video?"Video quality":"Image quality",path(library_),
            video?"Video (*.mp4 *.mkv *.mov *.m4v *.webm *.avi *.wmv *.mpeg *.mpg *.mts *.m2ts *.3gp)":
                "Images (*.png *.jpg *.jpeg *.bmp *.tif *.tiff *.webp)");
        if(source.isEmpty())return;
        if(is_video(source)!=video){QMessageBox::warning(this,"Media type","Select a supported media file.");return;}
        auto args=worker_args(source);
        if(args.isEmpty()){QMessageBox::warning(this,"Native runtime","The decoder worker is unavailable.");return;}
        args[0]+="-quality-appcontainer";
        start(exe("media_cli"),args,[this,video](const QByteArray& bytes){
            QDialog dialog(this);
            dialog.setWindowTitle(video?"Video quality":"Image quality");
            dialog.resize(740,560);
            auto* layout=new QVBoxLayout(&dialog);
            auto* evidence=new QPlainTextEdit;
            evidence->setReadOnly(true);
            evidence->setPlainText(QString::fromUtf8(QJsonDocument(json(bytes)).toJson(QJsonDocument::Indented)));
            layout->addWidget(evidence);
            auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close);
            layout->addWidget(buttons);
            connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
            dialog.exec();
        });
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
        setWindowFlag(Qt::FramelessWindowHint);
        resize(1280,760);
        setMinimumSize(1000,650);
        setFont(QFont("Segoe UI",9));
        panel_->setObjectName("desktopShell");
        setStyleSheet(R"qss(
            QWidget#desktopShell, QStackedWidget#desktopPages, QWidget#settingsContent { background: white; color: #292929; }
            QFrame#appHeader { background: #771719; border: 0; }
            QFrame#appHeader QLabel { background: transparent; color: white; font-weight: 600; }
            QToolButton[role="captionButton"] { background: transparent; border: 0; border-radius: 0; color: white; font-size: 15px; }
            QToolButton[role="captionButton"]:hover { background: #944044; }
            QToolButton#windowClose:hover { background: #bb2428; }
            QFrame#commandRibbon { background: white; border: 0; border-bottom: 1px solid #dedede; }
            QToolButton[role="command"] { background: transparent; border: 1px solid transparent; border-radius: 4px; color: #383838; padding: 5px 3px; font-size: 12px; }
            QToolButton[role="command"]:hover { background: #f5eeee; border-color: #eee3e3; }
            QToolButton[role="command"]:pressed { background: #eedddd; }
            QToolButton[role="command"]:focus { border-color: #a56b6c; }
            QToolButton[role="command"]:disabled { color: #aaa; }
            QToolButton[role="command"]::menu-indicator { subcontrol-origin: padding; subcontrol-position: bottom right; width: 9px; right: 3px; bottom: 5px; }
            QMenu { background: white; border: 1px solid #dedede; padding: 5px; }
            QMenu::item { padding: 7px 25px 7px 12px; }
            QMenu::item:selected { background: #f5eeee; color: #771719; }
            QMenu::item:disabled { color: #aaa; }
            QMenu::separator { height: 1px; background: #e5e0e0; margin: 4px 6px; }
            QFrame#ribbonDivider { background: #e5e5e5; border: 0; }
            QWidget#rail { background: #fafafa; border-right: 1px solid #e5e5e5; }
            QListWidget#desktopNavigation { background: transparent; border: 0; outline: 0; }
            QListWidget#desktopNavigation::item { border-left: 3px solid transparent; padding: 5px; }
            QListWidget#desktopNavigation::item:selected { background: #f0eaea; border-left: 3px solid #771719; }
            QListWidget#desktopNavigation::item:hover { background: #f6f0f0; }
            QWidget#folderPane { background: #fbfbfb; border-right: 1px solid #dedede; }
            QLabel#folderTitle { font-size: 16px; font-weight: 600; }
            QListWidget#folderNavigation { background: transparent; border: 0; outline: 0; }
            QListWidget#folderNavigation::item { padding: 5px 7px; }
            QListWidget#folderNavigation::item:selected { background: #e9e9e9; color: #292929; }
            QListWidget#folderNavigation::item:hover { background: #f1f1f1; }
            QLabel#pageTitle { font-size: 18px; font-weight: 600; }
            QLabel#sectionTitle { font-size: 15px; font-weight: 600; }
            QLabel#queueTitle, QLabel#workspaceTitle { font-size: 17px; font-weight: 600; }
            QLabel#selectedTitle { font-size: 17px; font-weight: 600; }
            QLabel[role="metricValue"] { font-size: 21px; font-weight: 600; }
            QLabel[role="metricLabel"] { font-size: 11px; color: #666; }
            QFrame#metricsStrip { background: white; border: 0; border-bottom: 1px solid #e5e5e5; }
            QFrame#metricDivider { background: #ececec; border: 0; }
            QListWidget#overviewQueue { background: white; border: 0; border-right: 1px solid #dedede; outline: 0; }
            QListWidget#overviewQueue::item { border-bottom: 1px solid #eaeaea; padding: 6px 9px; }
            QListWidget#overviewQueue::item:selected { background: #ececec; color: #292929; border-left: 3px solid #771719; }
            QListWidget#overviewQueue::item:hover { background: #f6f6f6; }
            QComboBox#overviewFilter { border: 0; border-bottom: 1px solid #dedede; padding: 6px; background: white; }
            QScrollArea#detailScroll, QScrollArea#settingsScroll { background: white; border: 0; }
            QFrame#detailFile { background: #fafafa; border: 1px solid #e2e2e2; }
            QFrame#detailFile QLabel { background: transparent; }
            QGroupBox { background: white; border: 1px solid #dedede; border-radius: 3px; margin-top: 15px; padding: 10px; font-weight: 600; }
            QGroupBox::title { subcontrol-origin: margin; left: 9px; padding: 0 4px; }
            QFrame#surface { background: white; border: 1px solid #e2e2e2; }
            QPushButton { background: white; color: #333; border: 1px solid #d7d7d7; border-radius: 3px; padding: 6px 10px; }
            QPushButton:hover { background: #f5f1f1; }
            QPushButton:disabled { background: #f7f7f7; color: #aaa; border-color: #e9e9e9; }
            QPushButton[role="primary"] { background: #771719; color: white; border-color: #771719; }
            QPushButton[role="primary"]:hover { background: #651315; }
            QLineEdit { background: white; color: #292929; border: 1px solid #d7d7d7; border-radius: 3px; padding: 6px; }
            QLineEdit:focus { border: 1px solid #9b3032; }
            QTreeWidget { background: white; alternate-background-color: #fafafa; border: 1px solid #dedede; }
            QTreeWidget::item { padding: 4px; }
            QTreeWidget::item:selected { background: #ececec; color: #292929; }
            QHeaderView::section { background: #f7f7f7; color: #444; padding: 7px; border: 0; border-right: 1px solid #e5e5e5; }
            QLabel#taskState { color: #771719; font-size: 10px; }
        )qss");
        auto* shell=new QVBoxLayout(panel_);
        shell->setContentsMargins(0,0,0,0);
        shell->setSpacing(0);
        auto* header=new TitleBar;
        header->setObjectName("appHeader");
        header->setFixedHeight(40);
        auto* header_layout=new QHBoxLayout(header);
        header_layout->setContentsMargins(14,0,0,0);
        header_layout->setSpacing(0);
        auto* brand=new QLabel("▣   MediaIntelligence");
        brand->setObjectName("brand");
        brand->setAttribute(Qt::WA_TransparentForMouseEvents);
        header_layout->addWidget(brand);
        header_layout->addStretch();
        const auto caption_button=[header_layout](const QString& symbol,const char* name,const QString& label){
            auto* button=new QToolButton;
            button->setObjectName(name);
            button->setProperty("role","captionButton");
            button->setText(symbol);
            button->setToolTip(label);
            button->setAccessibleName(label);
            button->setFixedSize(46,40);
            header_layout->addWidget(button);
            return button;
        };
        auto* minimize=caption_button("−","windowMinimize","Minimize");
        maximize_button_=caption_button("□","windowMaximize","Maximize");
        auto* close=caption_button("×","windowClose","Close");
        connect(minimize,&QToolButton::clicked,this,&QWidget::showMinimized);
        connect(maximize_button_,&QToolButton::clicked,this,[this]{
            if(isMaximized())showNormal();
            else showMaximized();
        });
        connect(close,&QToolButton::clicked,this,&QWidget::close);
        shell->addWidget(header);
        auto* ribbon=new QFrame;
        ribbon->setObjectName("commandRibbon");
        ribbon->setFixedHeight(76);
        auto* ribbon_layout=new QHBoxLayout(ribbon);
        ribbon_layout->setContentsMargins(12,4,12,4);
        ribbon_layout->setSpacing(4);
        shell->addWidget(ribbon);

        auto* body=new QWidget;
        auto* body_layout=new QHBoxLayout(body);
        body_layout->setContentsMargins(0,0,0,0);
        body_layout->setSpacing(0);
        shell->addWidget(body,1);
        auto* rail=new QWidget;
        rail->setObjectName("rail");
        rail->setFixedWidth(44);
        auto* rail_layout=new QVBoxLayout(rail);
        rail_layout->setContentsMargins(0,8,0,7);
        rail_layout->setSpacing(0);
        body_layout->addWidget(rail);
        auto* navigation=new QListWidget;
        navigation->setObjectName("desktopNavigation");
        navigation->setAccessibleName("Desktop navigation");
        navigation->setIconSize(QSize(21,21));
        navigation->setUniformItemSizes(true);
        navigation->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        rail_layout->addWidget(navigation,1);
        task_state_->setObjectName("taskState");
        rail_layout->addWidget(task_state_);
        task_state_->hide();
        auto* folder_pane=new QWidget;
        folder_pane->setObjectName("folderPane");
        folder_pane->setFixedWidth(208);
        auto* folder_layout=new QVBoxLayout(folder_pane);
        folder_layout->setContentsMargins(10,15,7,10);
        folder_layout->setSpacing(7);
        auto* folder_title=new QLabel("Library");
        folder_title->setObjectName("folderTitle");
        folder_layout->addWidget(folder_title);
        auto* folders=new QListWidget;
        folders->setObjectName("folderNavigation");
        folders->setAccessibleName("Library navigation");
        folder_layout->addWidget(folders,1);
        body_layout->addWidget(folder_pane);
        auto* work=new QWidget;
        auto* work_layout=new QVBoxLayout(work);
        work_layout->setContentsMargins(0,0,0,0);
        work_layout->setSpacing(0);
        body_layout->addWidget(work,1);
        auto* pages=new QStackedWidget;
        pages->setObjectName("desktopPages");
        work_layout->addWidget(pages,1);
        auto* slide=new QPropertyAnimation(pages);
        slide->setPropertyName("pos");
        slide->setDuration(160);
        slide->setEasingCurve(QEasingCurve::OutCubic);
        connect(slide,&QPropertyAnimation::finished,pages,[pages,slide]{
            if(auto* previous=qobject_cast<QWidget*>(slide->targetObject()))previous->move(pages->contentsRect().topLeft());
        });
        connect(navigation,&QListWidget::currentRowChanged,pages,[pages,slide](int index){
            if(index<0||index>=pages->count()||index==pages->currentIndex())return;
            slide->stop();
            if(auto* previous=qobject_cast<QWidget*>(slide->targetObject()))previous->move(pages->contentsRect().topLeft());
            const int direction=index>pages->currentIndex()?1:-1;
            pages->setCurrentIndex(index);
            auto* current=pages->currentWidget();
            const auto base=pages->contentsRect().topLeft();
            if(!pages->isVisible()||QApplication::arguments().contains("--self-test"))return;
            slide->setTargetObject(current);
            slide->setStartValue(base+QPoint(18*direction,0));
            slide->setEndValue(base);
            slide->start();
        });
        const auto page=[&](const QString& name,const QString& key,DesktopGlyph glyph){
            auto* widget=new QWidget;
            widget->setObjectName(key);
            auto* column=new QVBoxLayout(widget);
            column->setContentsMargins(key=="overviewPage"?0:18,key=="overviewPage"?0:16,key=="overviewPage"?0:18,key=="overviewPage"?0:16);
            column->setSpacing(10);
            if(key!="overviewPage"){
                auto* title=new QLabel(name);
                title->setObjectName("pageTitle");
                column->addWidget(title);
            }
            pages->addWidget(widget);
            auto* nav_item=new QListWidgetItem(desktop_icon(glyph,QColor("#771719")),QString(),navigation);
            nav_item->setToolTip(name);
            nav_item->setData(Qt::AccessibleTextRole,name);
            nav_item->setSizeHint(QSize(42,42));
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
            button->setMinimumHeight(31);
            grid->addWidget(button,row,col);
            return button;
        };
        const auto surface=[](QVBoxLayout* parent_layout,const QString& name){
            auto* frame=new QFrame;
            frame->setObjectName("surface");
            auto* column=new QVBoxLayout(frame);
            column->setContentsMargins(13,11,13,11);
            column->setSpacing(8);
            auto* label=new QLabel(name);
            label->setObjectName("sectionTitle");
            column->addWidget(label);
            parent_layout->addWidget(frame);
            return column;
        };
        const auto primary=[](QPushButton* button){button->setProperty("role","primary");};

        auto* home=page("Overview","overviewPage",DesktopGlyph::Home);
        auto* main_split=new QSplitter(Qt::Horizontal);
        main_split->setChildrenCollapsible(false);
        home->addWidget(main_split,1);
        auto* queue_pane=new QWidget;
        queue_pane->setObjectName("queuePane");
        auto* queue_layout=new QVBoxLayout(queue_pane);
        queue_layout->setContentsMargins(0,0,0,0);
        queue_layout->setSpacing(0);
        auto* queue_heading=new QLabel("Match groups");
        queue_heading->setObjectName("queueTitle");
        queue_heading->setContentsMargins(15,16,0,9);
        queue_layout->addWidget(queue_heading);
        overview_filter_->setObjectName("overviewFilter");
        overview_filter_->addItems({"All","Exact","Similar"});
        queue_layout->addWidget(overview_filter_);
        overview_queue_->setObjectName("overviewQueue");
        overview_queue_->setAccessibleName("Match candidates");
        overview_queue_->setWordWrap(false);
        queue_layout->addWidget(overview_queue_,1);
        auto* queue_pagination=new QHBoxLayout;
        queue_pagination->setContentsMargins(8,7,8,7);
        queue_pagination->addWidget(overview_previous_);
        queue_pagination->addWidget(overview_next_);
        queue_layout->addLayout(queue_pagination);
        main_split->addWidget(queue_pane);

        auto* detail_scroll=new QScrollArea;
        detail_scroll->setObjectName("detailScroll");
        detail_scroll->setWidgetResizable(true);
        auto* detail=new QWidget;
        auto* detail_layout=new QVBoxLayout(detail);
        detail_layout->setContentsMargins(18,14,18,18);
        detail_layout->setSpacing(11);
        auto* library_bar=new QHBoxLayout;
        auto* library_summary=new QLabel("Media library");
        library_summary->setObjectName("workspaceTitle");
        library_summary->setTextFormat(Qt::PlainText);
        library_summary->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        library_bar->addWidget(library_summary,1);
        auto* choose_library=new QPushButton("Change library");
        choose_library->setObjectName("chooseLibrary");
        library_bar->addWidget(choose_library);
        auto* open_settings=new QPushButton("Settings");
        open_settings->setObjectName("openSettings");
        library_bar->addWidget(open_settings);
        detail_layout->addLayout(library_bar);
        auto* metrics=new QFrame;
        metrics->setObjectName("metricsStrip");
        auto* metrics_layout=new QHBoxLayout(metrics);
        metrics_layout->setContentsMargins(0,10,0,12);
        metrics_layout->setSpacing(8);
        const QStringList metric_names{"Files","Exact groups","Similar groups","Relations"};
        for(int index=0;index<metric_names.size();++index){
            if(index){auto* divider=new QFrame;divider->setObjectName("metricDivider");divider->setFixedWidth(1);metrics_layout->addWidget(divider);}
            auto* metric=new QVBoxLayout;
            metric->setSpacing(2);
            auto* value=new QLabel;
            value->setObjectName(QString("dashboardValue%1").arg(index));
            value->setProperty("role","metricValue");
            value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            auto* label=new QLabel(metric_names[index]);
            label->setProperty("role","metricLabel");
            metric->addWidget(value);
            metric->addWidget(label);
            dashboard_values_.push_back(value);
            metrics_layout->addLayout(metric,1);
        }
        detail_layout->addWidget(metrics);
        auto* selected_bar=new QHBoxLayout;
        selected_title_->setObjectName("selectedTitle");
        selected_title_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        selected_bar->addWidget(selected_title_,1);
        selected_bar->addWidget(overview_compare_);
        overview_archive_->setObjectName("overviewArchive");
        primary(overview_archive_);
        selected_bar->addWidget(overview_archive_);
        detail_layout->addLayout(selected_bar);
        auto* selected_files=new QFrame;
        selected_files->setObjectName("detailFile");
        auto* selected_layout=new QFormLayout(selected_files);
        selected_layout->setContentsMargins(13,12,13,12);
        selected_layout->setVerticalSpacing(12);
        selected_candidate_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        selected_keeper_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        selected_layout->addRow("Candidate",selected_candidate_);
        selected_layout->addRow("Keeper",selected_keeper_);
        selected_layout->addRow("SHA-256",selected_hash_);
        detail_layout->addWidget(selected_files);
        dashboard_source_=new QLabel("No completed review",detail);
        dashboard_source_->hide();
        auto* analysis_title=new QLabel("Group counts");
        analysis_title->setObjectName("sectionTitle");
        detail_layout->addWidget(analysis_title);
        dashboard_chart_=new MatchChart;
        dashboard_chart_->setObjectName("matchChart");
        detail_layout->addWidget(dashboard_chart_);
        detail_layout->addStretch(1);
        auto* home_review_actions=new QHBoxLayout;
        auto* start_review=new QPushButton("Scan library");
        start_review->setObjectName("startDashboardReview");
        primary(start_review);
        auto* open_report=new QPushButton("Open review");
        open_report->setObjectName("openDashboardReview");
        home_review_actions->addWidget(start_review);
        home_review_actions->addWidget(open_report);
        home_review_actions->addStretch();
        detail_layout->addLayout(home_review_actions);
        detail_scroll->setWidget(detail);
        main_split->addWidget(detail_scroll);
        main_split->setSizes({330,690});
        dashboard_animation_=new QVariantAnimation(this);
        dashboard_animation_->setDuration(300);
        dashboard_animation_->setEasingCurve(QEasingCurve::OutCubic);
        connect(dashboard_animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& fraction){
            if(dashboard_chart_)dashboard_chart_->set_fraction(fraction.toReal());
        });
        clear_dashboard();

        auto* review=page("Duplicate Review","duplicateReviewPage",DesktopGlyph::Duplicate);
        auto* review_actions=section(review,"Library evidence");
        auto* scan=action(review_actions,"Scan and review","scanLibrary",0,0);
        primary(scan);
        auto* reopen=action(review_actions,"Open review database","openReview",0,1);
        connect(start_review,&QPushButton::clicked,this,[navigation,scan]{navigation->setCurrentRow(1);scan->click();});
        connect(open_report,&QPushButton::clicked,this,[navigation,reopen]{navigation->setCurrentRow(1);reopen->click();});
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

        auto* image=page("Image Analysis","imageAnalysisPage",DesktopGlyph::Image);
        auto* image_actions=section(image,"Image evidence");
        auto* maps=action(image_actions,"Image heatmaps","imageHeatmaps",0,0);
        primary(maps);
        auto* image_note=new QLabel("Analysis is read-only. Forensic scores and heatmaps do not establish authenticity.");
        image_note->setWordWrap(true);
        image->addWidget(image_note);
        image->addStretch();

        auto* audio=page("Audio Analysis","audioAnalysisPage",DesktopGlyph::Audio);
        auto* audio_actions=section(audio,"Audio evidence");
        auto* audio_scan=action(audio_actions,"Audio library review","scanAudioLibrary",0,0);
        primary(audio_scan);
        auto* audio_open=action(audio_actions,"Audio evidence","openAudioEvidence",0,1);
        auto* audio_quality=action(audio_actions,"Audio quality","audioQuality",1,0);
#ifdef MEDIA_AUDIO_PLAYBACK
        auto* audition=action(audio_actions,"Audio A/B audition","audioAudition",1,1);
#endif
        audio->addStretch();

        auto* transactions=page("File Operations","fileOperationsPage",DesktopGlyph::Files);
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

        auto* setup=page("Settings","workspacePage",DesktopGlyph::Settings);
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

        const auto folder_entry=[folders](const QString& title,DesktopGlyph glyph){
            auto* item=new QListWidgetItem(desktop_icon(glyph,QColor("#771719")),title,folders);
            item->setSizeHint(QSize(0,31));
            return item;
        };
        const auto folder_caption=[folders](const QString& title){
            auto* item=new QListWidgetItem(title,folders);
            item->setFlags(Qt::NoItemFlags);
            item->setSizeHint(QSize(0,28));
        };
        folder_caption("LIBRARY");
        folder_entry("All media",DesktopGlyph::Folder);
        folder_entry("Exact matches",DesktopGlyph::Duplicate);
        folder_entry("Similar matches",DesktopGlyph::Duplicate);
        folder_caption("ANALYSIS");
        folder_entry("Images",DesktopGlyph::Image);
        folder_entry("Audio",DesktopGlyph::Audio);
        folder_caption("MANAGE");
        folder_entry("File operations",DesktopGlyph::Files);
        folder_entry("Settings",DesktopGlyph::Settings);
        connect(folders,&QListWidget::currentRowChanged,this,[this,navigation](int row){
            if(row>=1&&row<=3){navigation->setCurrentRow(0);overview_filter_->setCurrentIndex(row-1);}
            else if(row==5)navigation->setCurrentRow(2);
            else if(row==6)navigation->setCurrentRow(3);
            else if(row==8)navigation->setCurrentRow(4);
            else if(row==9)navigation->setCurrentRow(5);
        });
        connect(navigation,&QListWidget::currentRowChanged,this,[this,folders,folder_title](int row){
            if(row==0)refresh_overview_rows();
            const int folder_row=row==0?1:row==1?2:row==2?5:row==3?6:row==4?8:9;
            if(row!=0&&folders->currentRow()!=folder_row){const QSignalBlocker blocked(folders);folders->setCurrentRow(folder_row);}
            folder_title->setText(row==2?"Images":row==3?"Audio":row==4?"Files":row==5?"Settings":"Library");
        });
        connect(overview_filter_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int){refresh_overview_rows();});
        connect(overview_queue_,&QListWidget::currentItemChanged,this,[this](QListWidgetItem* current,QListWidgetItem*){
            groups_->setCurrentItem(current?groups_->topLevelItem(current->data(Qt::UserRole).toInt()):nullptr);
            update_overview_detail();
        });
        connect(groups_,&QTreeWidget::currentItemChanged,this,[this](QTreeWidgetItem*,QTreeWidgetItem*){
            update_overview_detail();
        });
        connect(overview_previous_,&QPushButton::clicked,previous_,&QPushButton::click);
        connect(overview_next_,&QPushButton::clicked,next_,&QPushButton::click);
        connect(overview_compare_,&QPushButton::clicked,this,[this,navigation]{
            navigation->setCurrentRow(1);
            if(auto* button=findChild<QPushButton*>("comparePreviews"))button->click();
        });
        connect(overview_archive_,&QPushButton::clicked,this,[this,navigation]{
            navigation->setCurrentRow(1);
            if(auto* button=findChild<QPushButton*>("archiveSelected"))button->click();
        });
        const auto invoke=[this,navigation](int page_index,const QString& key){
            navigation->setCurrentRow(page_index);
            if(!key.isEmpty()){
                if(auto* target=findChild<QPushButton*>(key);target&&target->isEnabled())target->click();
            }
        };
        const auto command=[ribbon_layout](const QString& label,const QString& object,DesktopGlyph glyph,const QString& description){
            auto* button=new QToolButton;
            button->setObjectName(object);
            button->setText(label);
            button->setToolTip(description);
            button->setAccessibleName(label);
            button->setIcon(desktop_icon(glyph,QColor("#771719")));
            button->setIconSize(QSize(26,26));
            button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            button->setProperty("role","command");
            button->setFixedSize(76,66);
            ribbon_layout->addWidget(button);
            return button;
        };
        const auto popup=[](QToolButton* button){
            auto* menu=new QMenu(button);
            button->setMenu(menu);
            button->setPopupMode(QToolButton::InstantPopup);
            return menu;
        };
        const auto entry=[this,invoke](QMenu* menu,const QString& title,int page_index,const QString& key,const QString& object=QString()){
            auto* menu_action=menu->addAction(title);
            if(!object.isEmpty())menu_action->setObjectName(object);
            connect(menu_action,&QAction::triggered,this,[invoke,page_index,key]{invoke(page_index,key);});
            return menu_action;
        };
        const auto divider=[ribbon_layout]{
            auto* line=new QFrame;
            line->setObjectName("ribbonDivider");
            line->setFixedSize(1,48);
            ribbon_layout->addWidget(line);
        };

        auto* library_menu=popup(command("Library","commandLibrary",DesktopGlyph::Folder,"Media library"));
        entry(library_menu,"Select library...",0,"chooseLibrary");
        entry(library_menu,"Library workspace",0,QString());
        auto* scan_menu=popup(command("Scan","commandScan",DesktopGlyph::Scan,"Start a media analysis"));
        entry(scan_menu,"Library scan...",1,"scanLibrary");
        entry(scan_menu,"Audio similarity scan...",3,"scanAudioLibrary");
        auto* review_menu=popup(command("Review","commandReview",DesktopGlyph::Review,"Review analysis evidence"));
        entry(review_menu,"Review workspace",1,QString());
        entry(review_menu,"Open library review...",1,"openReview");
        entry(review_menu,"Open audio review...",3,"openAudioEvidence");
        review_menu->addSeparator();
        entry(review_menu,"Keeper recommendations...",1,"keeperRecommendations","commandKeeperAdvice")->setEnabled(false);
        divider();

        auto* compare_command=command("Compare","commandCompare",DesktopGlyph::Compare,"Compare selected media");
        connect(compare_command,&QToolButton::clicked,this,[invoke]{invoke(1,"comparePreviews");});
        compare_command->setEnabled(false);
        auto* image_menu=popup(command("Image","commandImage",DesktopGlyph::Image,"Image analysis and evidence"));
        entry(image_menu,"Image workspace",2,QString());
        entry(image_menu,"Evidence heatmaps...",2,"imageHeatmaps");
        connect(image_menu->addAction("Image quality..."),&QAction::triggered,this,[this]{inspect_quality(false);});
        auto* video_menu=popup(command("Video","commandVideo",DesktopGlyph::Video,"Native video analysis"));
        connect(video_menu->addAction("Video quality..."),&QAction::triggered,this,[this]{inspect_quality(true);});
        entry(video_menu,"Compare selected video frames",1,"comparePreviews","commandVideoCompare")->setEnabled(false);
        auto* audio_menu=popup(command("Audio","commandAudio",DesktopGlyph::Audio,"Audio analysis and evidence"));
        entry(audio_menu,"Audio workspace",3,QString());
        entry(audio_menu,"Audio similarity scan...",3,"scanAudioLibrary");
        entry(audio_menu,"Open audio review...",3,"openAudioEvidence");
        entry(audio_menu,"Audio quality...",3,"audioQuality");
#ifdef MEDIA_AUDIO_PLAYBACK
        entry(audio_menu,"A/B audition...",3,"audioAudition");
#endif
        divider();

        auto* archive_menu=popup(command("Archive","commandArchive",DesktopGlyph::Archive,"Reversible archive and transfer"));
        entry(archive_menu,"Archive selected candidate...",1,"archiveSelected","commandArchiveSelected")->setEnabled(false);
        entry(archive_menu,"Archive exact group...",1,"archiveExactGroup","commandArchiveExact")->setEnabled(false);
        archive_menu->addSeparator();
        entry(archive_menu,"Cross-volume plan...",4,"crossVolumePlan");
        entry(archive_menu,"Cross-volume operation...",4,"crossVolumeOperation");
        auto* rename_command=command("Rename","commandRename",DesktopGlyph::Rename,"Preview and approve a batch rename");
        connect(rename_command,&QToolButton::clicked,this,[invoke]{invoke(4,"batchRename");});
        auto* recovery_menu=popup(command("Recovery","commandRecovery",DesktopGlyph::Recovery,"Undo and recovery operations"));
        entry(recovery_menu,"Undo archive...",4,"undoArchive");
        entry(recovery_menu,"Undo rename...",4,"undoRename");
        recovery_menu->addSeparator();
        entry(recovery_menu,"Recovery status...",4,"recoveryStatus");
        divider();
        auto* settings_menu=popup(command("Settings","commandSettings",DesktopGlyph::Settings,"Application configuration"));
        entry(settings_menu,"Workspace settings",5,QString());
        connect(settings_menu->addAction("Diagnostics"),&QAction::triggered,this,[this]{if(diagnostics_)diagnostics_->show();});
        ribbon_layout->addStretch();
        update_overview_detail();

        const auto refresh_summary=[this,library_summary]{
            const auto location=library_->text().trimmed().isEmpty()?QString("Media library"):QDir::toNativeSeparators(path(library_));
            library_summary->setText(library_->text().trimmed().isEmpty()?location:QFileInfo(location).fileName());
            library_summary->setToolTip(location);
        };
        for(auto* edit:{python_,repo_,bin_,workspace_,library_,model_,sha_})
            connect(edit,&QLineEdit::textChanged,this,refresh_summary);
        refresh_summary();
        connect(library_,&QLineEdit::textChanged,this,[this]{refresh_dashboard();refresh_overview_rows();});
        connect(choose_library,&QPushButton::clicked,this,[this]{
            const auto selected=QFileDialog::getExistingDirectory(this,"Choose media library",library_->text());
            if(!selected.isEmpty())library_->setText(selected);
        });
        connect(open_settings,&QPushButton::clicked,this,[navigation]{navigation->setCurrentRow(5);});

        auto* diagnostics=new QDialog(this);
        diagnostics_=diagnostics;
        diagnostics->setObjectName("diagnosticsDialog");
        diagnostics->setWindowTitle("Diagnostics");
        diagnostics->resize(850,520);
        auto* diagnostics_layout=new QVBoxLayout(diagnostics);
        log_->setObjectName("activityLog");
        log_->setReadOnly(true);
        log_->setMaximumBlockCount(2000);
        diagnostics_layout->addWidget(log_,1);
        auto* close_details=new QDialogButtonBox(QDialogButtonBox::Close);
        diagnostics_layout->addWidget(close_details);
        connect(close_details,&QDialogButtonBox::rejected,diagnostics,&QDialog::hide);
        auto* details=new QPushButton("Diagnostics");
        details->setObjectName("openDiagnostics");
        connect(details,&QPushButton::clicked,this,[diagnostics]{diagnostics->show();diagnostics->raise();diagnostics->activateWindow();});
        auto* diagnostics_section=surface(setup_layout,"Support");
        diagnostics_section->addWidget(details,0,Qt::AlignLeft);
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
            if(error==QProcess::FailedToStart){completed_={};panel_->setEnabled(true);task_timer_.stop();task_state_->hide();if(diagnostics_)diagnostics_->show();}
        });
        connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
            output_+=process_.readAllStandardOutput();
            task_timer_.stop();task_state_->hide();
            panel_->setEnabled(true);auto done=std::move(completed_);completed_={};
            if(code!=0||status!=QProcess::NormalExit||output_overflow_){
                append("Task failed or output limit exceeded; no automatic replay. Exit "+QString::number(code));
                if(diagnostics_)diagnostics_->show();return;
            }
            append(QString::fromUtf8(output_.left(8192)));
            if(done)done(output_);
            else if(diagnostics_)diagnostics_->show();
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
            groups_->clear();clear_dashboard();database_=out;review_root_=path(library_);page_offset_=0;previous_->setEnabled(false);next_->setEnabled(false);refresh_overview_rows();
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
            {"chooseLibrary","openSettings","startDashboardReview","openDashboardReview","overviewArchive"},
            {"scanLibrary","openReview","comparePreviews","selectedQuality","keeperRecommendations","archiveSelected","archiveExactGroup"},
            {"imageHeatmaps"},
            {"scanAudioLibrary","openAudioEvidence","audioQuality"},
            {"batchRename","undoRename","undoArchive","recoveryStatus","crossVolumePlan","crossVolumeOperation"},
            {"initializeWorkspace","initializeQuarantine","openDiagnostics"}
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
        auto* queue=findChild<QListWidget*>("overviewQueue");
        auto* folders=findChild<QListWidget*>("folderNavigation");
        if(!pages->widget(1)->isAncestorOf(groups_)||!log_->isReadOnly()||panel_->isAncestorOf(log_)||
            !diagnostics||!diagnostics->isAncestorOf(log_)||diagnostics->isVisible()||
            !task_state_->isHidden()||findChild<QStatusBar*>()||!queue||!folders||folders->count()!=10||
            !(windowFlags()&Qt::FramelessWindowHint)||!findChild<QFrame*>("appHeader")||
            !findChild<QToolButton*>("windowMinimize")||!findChild<QToolButton*>("windowMaximize")||
            !findChild<QToolButton*>("windowClose")||findChild<QLineEdit*>("overviewSearch")||
            !findChild<QToolButton*>("commandCompare"))return false;
        auto* ribbon=findChild<QFrame*>("commandRibbon");
        if(!ribbon||findChild<QFrame*>("menuRow"))return false;
        const QStringList command_names{"Library","Scan","Review","Compare","Image","Video","Audio","Archive","Rename","Recovery","Settings"};
        const auto commands=ribbon->findChildren<QToolButton*>(QString(),Qt::FindDirectChildrenOnly);
        if(commands.size()!=command_names.size()||ribbon->findChildren<QFrame*>("ribbonDivider",Qt::FindDirectChildrenOnly).size()!=3)return false;
        for(int i=0;i<command_names.size();++i){
            auto* button=commands[i];
            if(button->text()!=command_names[i]||button->icon().isNull()||button->iconSize()!=QSize(26,26))return false;
            if(i!=3&&i!=8&&(!button->menu()||button->menu()->actions().isEmpty()))return false;
        }
        auto* archive_selected_action=findChild<QAction*>("commandArchiveSelected");
        auto* archive_exact_action=findChild<QAction*>("commandArchiveExact");
        auto* video_compare_action=findChild<QAction*>("commandVideoCompare");
        auto* keeper_advice_action=findChild<QAction*>("commandKeeperAdvice");
        auto* compare_button=findChild<QToolButton*>("commandCompare");
        if(!archive_selected_action||!archive_exact_action||!video_compare_action||!keeper_advice_action||
            compare_button->isEnabled()||archive_selected_action->isEnabled()||
            archive_exact_action->isEnabled()||video_compare_action->isEnabled()||keeper_advice_action->isEnabled())return false;
        findChild<QToolButton*>("commandReview")->menu()->actions().first()->trigger();
        if(pages->currentIndex()!=1)return false;
        findChild<QToolButton*>("commandImage")->menu()->actions().first()->trigger();
        if(pages->currentIndex()!=2)return false;
        findChild<QToolButton*>("commandSettings")->menu()->actions().first()->trigger();
        if(pages->currentIndex()!=5)return false;
        navigation->setCurrentRow(0);
        if(!pages->widget(0)->findChild<QPushButton*>("startDashboardReview")||
            !pages->widget(0)->findChild<QPushButton*>("openDashboardReview")||!dashboard_chart_)return false;
        pages->widget(0)->findChild<QPushButton*>("openSettings")->click();
        if(pages->currentIndex()!=5)return false;
        folders->setCurrentRow(5);
        if(pages->currentIndex()!=2)return false;
        folders->setCurrentRow(1);
        if(pages->currentIndex()!=0||overview_filter_->currentIndex()!=0)return false;
        for(int index=1;index<=4;++index){
            navigation->setCurrentRow(0);
            navigation->setCurrentRow(index);
            if(pages->currentIndex()!=index)return false;
        }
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
                    q.exec("CREATE TABLE grouped(category TEXT,representative INTEGER,member INTEGER)")&&
                    q.exec(R"sql(INSERT INTO metadata VALUES('summary','{"complete":true,"review_only":true,"mutation_authorized":false,"files":202,"exact_groups":1,"review_groups":0,"edges":201}'))sql");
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
        if(groups_->topLevelItemCount()!=200||!next_->isEnabled()||previous_->isEnabled()||
            queue->count()!=200||!overview_next_->isEnabled()||overview_previous_->isEnabled()||
            !overview_compare_->isEnabled()||!overview_archive_->isEnabled()||
            !compare_button->isEnabled()||!archive_selected_action->isEnabled()||!archive_exact_action->isEnabled()||
            video_compare_action->isEnabled()||!keeper_advice_action->isEnabled()||
            dashboard_values_.size()!=4||dashboard_values_[0]->text()!=QLocale().toString(202)||
            dashboard_values_[1]->text()!=QLocale().toString(1)||!dashboard_chart_->available()||
            dashboard_chart_->exact()!=1||dashboard_chart_->similar()!=0)return false;
        const auto snapshot=qEnvironmentVariable("MEDIA_DESKTOP_SNAPSHOT");
        if(!snapshot.isEmpty()){
            navigation->setCurrentRow(0);
            QApplication::processEvents();
            if(!grab().save(snapshot))return false;
            navigation->setCurrentRow(1);
        }
        overview_filter_->setCurrentIndex(2);
        if(queue->count()!=0||overview_compare_->isEnabled()||compare_button->isEnabled()||
            archive_selected_action->isEnabled()||archive_exact_action->isEnabled()||video_compare_action->isEnabled())return false;
        overview_filter_->setCurrentIndex(0);
        if(queue->count()!=200||!overview_compare_->isEnabled())return false;
        queue->setCurrentRow(1);
        if(groups_->currentItem()!=groups_->topLevelItem(1))return false;
        next_->click();
        if(groups_->topLevelItemCount()!=1||queue->count()!=1||next_->isEnabled()||!previous_->isEnabled())return false;
        previous_->click();
        if(groups_->topLevelItemCount()!=200)return false;
        const auto original=review_root_;review_root_=temp.filePath("missing");load_groups();
        if(groups_->topLevelItemCount()!=0)return false;
        review_root_=original;load_groups();invalidate_review();
        if(groups_->topLevelItemCount()!=0||queue->count()!=0||overview_compare_->isEnabled()||
            next_->isEnabled()||previous_->isEnabled()||
            dashboard_source_->text()!="No completed review"||dashboard_chart_->available()||
            compare_button->isEnabled()||archive_selected_action->isEnabled()||
            archive_exact_action->isEnabled()||video_compare_action->isEnabled()||keeper_advice_action->isEnabled())return false;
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
    void changeEvent(QEvent* event) override {
        QMainWindow::changeEvent(event);
        if(event->type()==QEvent::WindowStateChange&&maximize_button_){
            const bool maximized=isMaximized();
            maximize_button_->setText(maximized?"❐":"□");
            maximize_button_->setToolTip(maximized?"Restore":"Maximize");
            maximize_button_->setAccessibleName(maximized?"Restore":"Maximize");
        }
    }
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray& event_type,void* message,qintptr* result) override {
        if(event_type=="windows_generic_MSG"&&!isMaximized()&&!isFullScreen()){
            const auto* msg=static_cast<MSG*>(message);
            if(msg->message==WM_NCHITTEST){
                RECT bounds{};
                if(::GetWindowRect(msg->hwnd,&bounds)){
                    const int border=std::max(6,qRound(6*devicePixelRatioF()));
                    const int x=GET_X_LPARAM(msg->lParam),y=GET_Y_LPARAM(msg->lParam);
                    const bool left=x>=bounds.left&&x<bounds.left+border;
                    const bool right=x<bounds.right&&x>=bounds.right-border;
                    const bool top=y>=bounds.top&&y<bounds.top+border;
                    const bool bottom=y<bounds.bottom&&y>=bounds.bottom-border;
                    if(left||right||top||bottom){
                        *result=top?(left?HTTOPLEFT:right?HTTOPRIGHT:HTTOP):
                            bottom?(left?HTBOTTOMLEFT:right?HTBOTTOMRIGHT:HTBOTTOM):
                            left?HTLEFT:HTRIGHT;
                        return true;
                    }
                }
            }
        }
        return QMainWindow::nativeEvent(event_type,message,result);
    }
#endif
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

