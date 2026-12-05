#include "home.hpp"
#include "../components/icons.hpp"
#include "../components/storage_charts.hpp"
#include "../services/quick_scan.hpp"
#include "../services/dashboard_evidence_qt.hpp"
#include "../services/dashboard_panels_qt.hpp"
#include "../services/dashboard_charts_qt.hpp"
#include "../services/dashboard_history_qt.hpp"
#include "../services/home_visuals_qt.hpp"
#include <QSaveFile>
#ifdef MEDIA_DASHBOARD_QUALIFICATION
#include <QTemporaryDir>
#ifdef Q_OS_WIN
#include <winioctl.h>
#endif
#endif
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStylePainter>
#include <QStyleOptionButton>
#include <cstdio>
#include <QLinearGradient>
#include <cmath>
#include <array>
#include <algorithm>
#include <vector>
#include <QDateTime>
#include <QJsonDocument>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <limits>
#include <utility>

namespace {

QString bytes_text(qint64 bytes){
    if(bytes<0)return QStringLiteral("Unavailable");
    double value=static_cast<double>(bytes);
    const QStringList units{"B","KiB","MiB","GiB","TiB","PiB"};
    qsizetype i=0;
    while(value>=1024&&i+1<units.size()){value/=1024;++i;}
    return QString::number(value,'f',i?1:0)+" "+units[i];
}
QString count_text(qint64 n){return QLocale(QLocale::English,QLocale::UnitedStates).toString(n);}
QLabel* plain_label(const QString& text,const QString& name={}){
    auto* label=new QLabel(text);label->setTextFormat(Qt::PlainText);label->setObjectName(name);return label;
}
QString access_folder_name(const QString& folder){
    const std::array<std::pair<QStandardPaths::StandardLocation,const char*>,4> names{{
        {QStandardPaths::PicturesLocation,"Pictures"},{QStandardPaths::MoviesLocation,"Videos"},
        {QStandardPaths::MusicLocation,"Music"},{QStandardPaths::DownloadLocation,"Downloads"}}};
    QStringList matches;
    for(const auto& [kind,label]:names){
        const auto path=QDir::cleanPath(QDir::fromNativeSeparators(QStandardPaths::writableLocation(kind)));
        if(path.compare(folder,Qt::CaseInsensitive)==0)matches<<QString::fromLatin1(label);
    }
    if(folder.size()==3)return "Local volume ("+folder.left(2)+")";
    return matches.isEmpty()?QFileInfo(folder).fileName():matches.join(" / ");
}
class AccessFolderChoice final:public QCheckBox{
public:
    using QCheckBox::QCheckBox;
protected:
    bool hitButton(const QPoint& position)const override{return rect().contains(position);}
};
class AccessFolderCard final:public QFrame{
    QCheckBox* choice_{};
    QLabel* path_label_{};
    QString native_path_;
    QString title_;
public:
    AccessFolderCard(const QString& folder,bool selected,QWidget* owner=nullptr):QFrame(owner){
        setObjectName("accessFolderCard");
        auto* content_layout=new QHBoxLayout(this);content_layout->setContentsMargins(12,6,12,6);content_layout->setSpacing(8);
        const auto title=access_folder_name(folder);
        title_=title;
        const auto native_path=QDir::toNativeSeparators(folder);
        native_path_=native_path;
        choice_=new AccessFolderChoice(title,this);choice_->setObjectName("accessFolderChoice");
        choice_->setAccessibleName(title);choice_->setAccessibleDescription(native_path);
        choice_->setChecked(selected);
        content_layout->addWidget(choice_,1);
        path_label_=plain_label(fontMetrics().elidedText(native_path,Qt::ElideMiddle,210),"accessFolderPath");
        path_label_->setToolTip(native_path);
        path_label_->setAttribute(Qt::WA_TransparentForMouseEvents);
        path_label_->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        path_label_->setFixedWidth(210);
        content_layout->addWidget(path_label_);
        setToolTip(native_path);
        setCursor(Qt::PointingHandCursor);
        connect(choice_,&QCheckBox::toggled,this,[this](bool checked){
            setProperty("selected",checked);style()->unpolish(this);style()->polish(this);update();
        });
        setProperty("selected",selected);
#ifdef Q_OS_WIN
        setEnabled(quick_scan::fixed_path(folder)&&!quick_scan::root_identity(folder).isEmpty());
#else
        setEnabled(false);
#endif
        if(!isEnabled()){
            choice_->setChecked(false);setCursor(Qt::ArrowCursor);
            setToolTip("This location is unavailable or cannot be safely verified on a supported local volume.");
        }
    }
    QCheckBox* choice()const{return choice_;}
    void set_compact(bool compact){
        const int width=compact?125:210;
        path_label_->setFixedWidth(width);
        path_label_->setText(fontMetrics().elidedText(native_path_,Qt::ElideMiddle,width));
        choice_->setText(fontMetrics().elidedText(title_,Qt::ElideRight,compact?150:450));
    }
protected:
    void mouseReleaseEvent(QMouseEvent* event)override{
        if(isEnabled()&&event->button()==Qt::LeftButton&&rect().contains(event->position().toPoint())){
            choice_->setFocus(Qt::MouseFocusReason);choice_->toggle();event->accept();return;
        }
        QFrame::mouseReleaseEvent(event);
    }
};
class AccessPanel final:public QWidget{
    QList<AccessFolderCard*> cards_;
public:
    QList<QCheckBox*> checks;
    QStringList paths;
    QCheckBox* automatic_choice{};
    QPushButton* revoke_button{};
    QPushButton* allow_button{};
    QLabel* status{};
    std::function<void(const QStringList&,bool)> on_save;
    std::function<void()> on_revoke;
    AccessPanel(const QStringList& candidates,const QStringList& approved,bool automatic_enabled,QWidget* owner=nullptr):QWidget(owner){
        setObjectName("settingsPrivacy");
        auto* content_layout=new QVBoxLayout(this);content_layout->setContentsMargins(0,0,0,0);content_layout->setSpacing(6);
        auto* folders=new QGridLayout;folders->setContentsMargins(0,0,0,0);folders->setSpacing(4);
        const auto append=[this,folders](const QString& folder,bool selected){
            if(paths.contains(folder,Qt::CaseInsensitive))return;
            auto* card=new AccessFolderCard(folder,selected,this);
            cards_<<card;checks<<card->choice();paths<<folder;
            const int columns=paths.size()>6?2:1;
            for(int i=0;i<cards_.size();++i){
                folders->removeWidget(cards_[i]);
                cards_[i]->set_compact(columns==2);
                folders->addWidget(cards_[i],i/columns,i%columns);
            }
            connect(card->choice(),&QCheckBox::toggled,this,[this]{
                if(!allow_button)return;
                qsizetype count=0;
                for(const auto* check:checks)if(check->isEnabled()&&check->isChecked())++count;
                allow_button->setEnabled(count>0&&count<=quick_scan_authority::max_roots);
            });
        };
        for(const auto& folder:candidates)append(folder,approved.contains(folder,Qt::CaseInsensitive));
        content_layout->addLayout(folders);
        auto* actions=new QHBoxLayout;
        auto* add_folder=new QPushButton("Add folder");add_folder->setObjectName("accessAddFolder");
        actions->addWidget(add_folder);actions->addStretch();content_layout->addLayout(actions);
        connect(add_folder,&QPushButton::clicked,this,[this,append]{
            const auto selected=QFileDialog::getExistingDirectory(this,"Choose local folder");
            if(selected.isEmpty())return;
            const auto folder=QDir::cleanPath(QDir::fromNativeSeparators(selected));
#ifdef Q_OS_WIN
            if(quick_scan::root_identity(folder).isEmpty()){
                status->setText("This location cannot be safely verified.");return;
            }
#endif
            if(paths.contains(folder,Qt::CaseInsensitive)){
                for(qsizetype i=0;i<paths.size();++i)if(paths[i].compare(folder,Qt::CaseInsensitive)==0)checks[i]->setChecked(true);
                return;
            }
            append(folder,false);checks.last()->setChecked(true);
        });
        automatic_choice=new QCheckBox("Include automatic media content analysis",this);
        automatic_choice->setToolTip("Read media contents in approved folders to calculate quality, integrity and similarity. Files are never modified.");
        automatic_choice->setObjectName("automaticScanConsent");
        automatic_choice->setChecked(automatic_enabled);
        content_layout->addWidget(automatic_choice);
        automatic_choice->hide(); // Content review is separate from Home inventory.
        auto* footer=new QHBoxLayout;footer->setSpacing(8);
        revoke_button=new QPushButton("Revoke access");revoke_button->setObjectName("accessRevoke");
        revoke_button->setAccessibleDescription("Revoke folder access and clear Quick Scan results");
        footer->addWidget(revoke_button);
        footer->addStretch();
        allow_button=new QPushButton("Save access");allow_button->setObjectName("accessAllow");
        allow_button->setProperty("role","primary");footer->addWidget(allow_button);
        content_layout->addLayout(footer);
        status=plain_label(QString(),"accessStatus");content_layout->addWidget(status);
        connect(revoke_button,&QPushButton::clicked,this,[this]{if(on_revoke)on_revoke();});
        connect(allow_button,&QPushButton::clicked,this,[this]{if(on_save)on_save(selected_folders(),automatic_choice->isChecked());});
        allow_button->setEnabled(!selected_folders().isEmpty()&&selected_folders().size()<=quick_scan_authority::max_roots);
    }
    QStringList selected_folders()const{
        QStringList selected;
        for(qsizetype i=0;i<checks.size();++i)if(checks[i]->isEnabled()&&checks[i]->isChecked())selected<<paths[i];
        return selected;
    }
};
QString drive_name(const QJsonObject& volume){
    auto name=volume.value("label").toString();
    if(name.isEmpty())name="Local disk";
    return name+" ("+volume.value("root").toString().left(2)+")";
}
void clear_layout(QLayout* target){
    while(auto* item=target->takeAt(0)){
        if(auto* child_layout=item->layout())clear_layout(child_layout);
        if(auto* widget=item->widget())delete widget;
        delete item;
    }
}
class HomeIntroduction final:public QFrame{
public:
    explicit HomeIntroduction(QWidget* parent=nullptr):QFrame(parent){
        setObjectName("homeIntroduction");setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setMinimumHeight(76);
        setStyleSheet("QLabel { color: #ffffff; background: transparent; border:0; }");
        auto* content=new QHBoxLayout(this);content->setContentsMargins(26,10,26,10);content->setSpacing(0);
        auto* text=new QVBoxLayout;text->setSpacing(6);text->addStretch();
        auto* name=plain_label("MediaIntelligence");auto titleFont=name->font();titleFont.setPixelSize(29);titleFont.setBold(true);name->setFont(titleFont);text->addWidget(name);
        auto* lead=plain_label("Discover. Understand. Organize.");auto leadFont=lead->font();leadFont.setPixelSize(14);lead->setFont(leadFont);lead->setWordWrap(true);text->addWidget(lead);
        text->addStretch();content->addLayout(text,6);content->addStretch(4);
        setAccessibleName("MediaIntelligence introduction");
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const QRectF bounds=QRectF(rect()).adjusted(.5,.5,-.5,-.5);
        QPainterPath clip;clip.addRoundedRect(bounds,7,7);p.setClipPath(clip);
        QLinearGradient bg(bounds.topLeft(),bounds.bottomRight());
        bg.setColorAt(0,QColor("#601013"));bg.setColorAt(.55,QColor("#771719"));bg.setColorAt(1,QColor("#944044"));p.fillPath(clip,bg);
        const qreal w=bounds.width(),h=bounds.height();
        // Seamless guilloche-inspired pattern across the entire brand surface.
        // Use only the existing wine palette, with lower contrast beneath the title.
        const auto alphaAt=[&](qreal x,int opacity){return qRound(opacity*(.48+.52*qBound(0.,x/w,1.)));};
        const qreal pitch=qBound(18.,h*.22,42.);
        p.setBrush(Qt::NoBrush);
        for(int family=0;family<2;++family){
            for(qreal y=-h;y<h*2.;y+=pitch){
                QPainterPath line;line.moveTo(-pitch,y);
                for(qreal x=0.;x<w+pitch;x+=pitch/2.){
                    const qreal phase=x/(pitch*3.8)+(family?1.55:0.);
                    const qreal wave=std::sin(phase)*pitch*.72;
                    line.lineTo(x,y+(family?-wave:wave));
                }
                QLinearGradient ink(QPointF(0,0),QPointF(w,0));
                ink.setColorAt(0,QColor(237,223,223,alphaAt(0.,family?15:25)));
                ink.setColorAt(.5,QColor(237,223,223,alphaAt(w*.5,family?15:25)));
                ink.setColorAt(1,QColor(237,223,223,alphaAt(w,family?15:25)));
                p.setPen(QPen(QBrush(ink),.85));p.drawPath(line);
            }
        }
        // Repeated fine diamond motifs cover the complete background.
        for(int row=-1;row<=static_cast<int>(h/pitch)+1;++row){
            for(int col=-1;col<=static_cast<int>(w/(pitch*1.7))+1;++col){
                const qreal x=(static_cast<qreal>(col)+(row%2!=0?.5:0.))*pitch*1.7;
                const qreal y=static_cast<qreal>(row)*pitch;
                const qreal rx=pitch*.35,ry=pitch*.43;
                QPainterPath motif;motif.moveTo(x,y-ry);motif.quadTo(x+rx*.24,y-ry*.24,x+rx,y);motif.quadTo(x+rx*.24,y+ry*.24,x,y+ry);
                motif.quadTo(x-rx*.24,y+ry*.24,x-rx,y);motif.quadTo(x-rx*.24,y-ry*.24,x,y-ry);motif.closeSubpath();
                p.setPen(QPen(QColor(237,223,223,alphaAt(x,19)),.8));p.drawPath(motif);
            }
        }
        QLinearGradient veil(QPointF(0,0),QPointF(w,0));
        veil.setColorAt(0,QColor(96,16,19,65));veil.setColorAt(.46,QColor(96,16,19,25));veil.setColorAt(1,QColor(96,16,19,0));p.fillRect(bounds,veil);

    }
};
QFrame* dashboard_card(const QString& name,QVBoxLayout*& content_layout){
    auto* card=new QFrame;card->setObjectName(name);
    card->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    content_layout=new QVBoxLayout(card);content_layout->setContentsMargins(8,6,8,6);content_layout->setSpacing(4);
    return card;
}
void section_heading(QVBoxLayout* content_layout,const QString& title,DesktopGlyph icon){
    Q_UNUSED(icon);
    auto* header=new QWidget;header->setObjectName("homePanelHeader");header->setFixedHeight(20);
    auto* line=new QHBoxLayout(header);line->setContentsMargins(0,0,0,0);line->setSpacing(4);
    auto* label=plain_label(title,"storageSection");label->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);line->addWidget(label);line->addStretch(1);
    content_layout->addWidget(header,0);
}
// Use the same six expandable row slots in both bottom bar panels.
constexpr int dashboardRowHeight=16;
void dashboard_rows(QGridLayout* rows,int count=6){
    rows->setContentsMargins(0,0,0,0);
    rows->setHorizontalSpacing(5);rows->setVerticalSpacing(1);
    for(int row=0;row<count;++row){rows->setRowMinimumHeight(row,dashboardRowHeight);rows->setRowStretch(row,1);}
}
void dashboard_row_label(QWidget* label){
    label->setFixedHeight(dashboardRowHeight);
}
class DashboardBarSlot final:public QWidget{
public:
    explicit DashboardBarSlot(QProgressBar* bar=nullptr){
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setMinimumSize(0,dashboardRowHeight);
        if(bar){
            auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
            layout->addStretch(1);layout->addWidget(bar);layout->addStretch(1);
        }
    }
    QSize sizeHint()const override{return QSize(0,dashboardRowHeight);}
    QSize minimumSizeHint()const override{return QSize(0,dashboardRowHeight);}
};
void dashboard_bar(QGridLayout* grid,QProgressBar* bar,int row,int column){
    // The slot, rather than the fixed-height progress bar, participates in
    // vertical size negotiation. Both six-row grids therefore have identical
    // minimum/preferred heights and unbounded maximum row heights.
    grid->addWidget(new DashboardBarSlot(bar),row,column);
}
class DashboardPathButton final:public QPushButton{
public:
    using QPushButton::QPushButton;
protected:
    void paintEvent(QPaintEvent*)override{
        QStylePainter painter(this);QStyleOptionButton option;initStyleOption(&option);
        const auto available=style()->subElementRect(QStyle::SE_PushButtonContents,&option,this).width();
        option.text=fontMetrics().elidedText(text(),Qt::ElideMiddle,qMax(0,available-4));
        painter.drawControl(QStyle::CE_PushButton,option);
    }
};
// Metadata-only panels: all values come from the validated scan snapshot.
bool dashboard_totals(const QJsonObject& record,qint64& bytes,qint64& files){
    const auto types=record.value("types").toArray();if(types.size()!=3)return false;
    bytes=0;files=0;
    for(const auto& item:types){
        const auto row=item.toObject();const auto n=row.value("files").toInteger(-1),b=row.value("bytes").toInteger(-1);
        if(n<0||b<0||n>std::numeric_limits<qint64>::max()-files||b>std::numeric_limits<qint64>::max()-bytes)return false;
        files+=n;bytes+=b;
    }
    return true;
}
QFrame* fixed_footprint_panel(const QJsonObject& observed,const std::function<void(const QString&)>& open,int id,bool all){
    QVBoxLayout* layout{};auto* frame=dashboard_card("storageDirectoryFootprint",layout);frame->setProperty("dashboardPanel",id);
    Q_UNUSED(all);section_heading(layout,"Directory footprint",DesktopGlyph::Folder);
    const auto roots=observed.value("root_footprint").toObject();
    struct Root{QString path;qint64 bytes{},files{};};
    std::vector<Root> ranked;
    for(auto it=roots.begin();it!=roots.end();++it){
        qint64 bytes{},files{};
        if(dashboard_totals(it.value().toObject(),bytes,files))ranked.push_back({it.key(),bytes,files});
    }
    std::sort(ranked.begin(),ranked.end(),[](const Root& a,const Root& b){return a.bytes==b.bytes?a.path<b.path:a.bytes>b.bytes;});
    // Keep root totals separate from subfolder hotspots; never rank a parent and child as peers.
    std::vector<Root> display;
    for(const auto& root:ranked){if(display.size()>=6)break;display.push_back(root);}
    auto* rows=new QGridLayout;dashboard_rows(rows);
    rows->setColumnStretch(0,3);rows->setColumnStretch(1,2);
    const auto limit=display.size();
    for(std::size_t i=0;i<limit;++i){
        const auto& root=display[i];const int row=static_cast<int>(i);
        const auto label=QDir::toNativeSeparators(root.path);
        auto* name=new DashboardPathButton(label);name->setObjectName("dashboardRankLocation");name->setFlat(true);
        name->setMinimumWidth(0);name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);dashboard_row_label(name);
        name->setToolTip(root.path);QObject::connect(name,&QPushButton::clicked,frame,[open,path=root.path]{if(open)open(path);});
        rows->addWidget(name,row,0,Qt::AlignVCenter);auto* bar=new QProgressBar;bar->setObjectName("homeFootprintBar");bar->setStyleSheet("QProgressBar {background:#ece9e9; border:0; border-radius:4px;} QProgressBar::chunk {background:#944044; border-radius:4px;}");bar->setRange(0,1000);bar->setTextVisible(false);bar->setFixedHeight(8);bar->setProperty("capacityPressure","normal");bar->setProperty("homeDataRow",row);bar->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        bar->setValue(display.front().bytes?qRound(1000.*static_cast<double>(root.bytes)/static_cast<double>(display.front().bytes)):0);bar->setToolTip(count_text(root.files)+" files · "+bytes_text(root.bytes));dashboard_bar(rows,bar,row,1);
        auto* value=plain_label(bytes_text(root.bytes),"storageLegendValue");dashboard_row_label(value);value->setAlignment(Qt::AlignRight|Qt::AlignVCenter);rows->addWidget(value,row,2,Qt::AlignRight|Qt::AlignVCenter);
    }
    // Reserve the same row geometry even when fewer than six roots exist.
    for(int row=static_cast<int>(limit);row<6;++row)dashboard_bar(rows,nullptr,row,1);
    if(ranked.empty()){auto* empty=plain_label("No indexed folders","storageSubtle");dashboard_row_label(empty);rows->addWidget(empty,0,0,Qt::AlignVCenter);}
    auto* body=new QWidget;body->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);auto* bodyLayout=new QVBoxLayout(body);bodyLayout->setContentsMargins(0,0,0,0);bodyLayout->setSpacing(0);bodyLayout->addLayout(rows,1);layout->addWidget(body,1);return frame;
}
bool valid_types(const QJsonArray& types){
    if(types.size()!=3)return false;
    qint64 observed_count=0;
    for(const auto& entry:types){
        const auto item=entry.toObject();
        const auto files=item.value("files").toInteger(-1),bytes=item.value("bytes").toInteger(-1);
        if(files<0||files>2000000||bytes<0||observed_count>2000000-files)return false;
        observed_count+=files;
    }
    return true;
}
}
HomePage::HomePage(QWidget* parent):QWidget(parent),
    deep_(std::make_unique<dashboard_evidence_qt::Controller>()),deep_state_(std::make_unique<dashboard_evidence_qt::State>()){
    setObjectName("homePage");
    const auto saved=quick_scan_authority::load().value("roots").toObject();
    for(const auto& path:saved.keys())
        if(!approved_.contains(path,Qt::CaseInsensitive))approved_<<path;
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(16,10,16,10);layout->setSpacing(7);
    auto* header=new QWidget(this);auto* top=new QHBoxLayout(header);auto* heading_column=new QVBoxLayout;heading_column->setSpacing(0);
    heading_=plain_label("Home","pageTitle");heading_column->addWidget(heading_);
    subtitle_=plain_label(QString(),"homeSubtitle");heading_column->addWidget(subtitle_);
    top->addLayout(heading_column);top->addStretch();
    scan_status_=plain_label(QString(),"homeScanStatus");top->addWidget(scan_status_);
    refresh_button_=new QPushButton("Refresh");refresh_button_->setObjectName("homeRefreshDashboard");top->addWidget(refresh_button_);
    connect(refresh_button_,&QPushButton::clicked,this,&HomePage::refresh);
    cancel_=new QPushButton("Stop");cancel_->setObjectName("homeCancelScan");cancel_->hide();
    cancel_->setToolTip("Stop automatic scanning for this session");
    top->addWidget(cancel_);header->hide();
    // Keep scan controls available without a permanent header row.
    setContextMenuPolicy(Qt::CustomContextMenu);
    auto* refreshAction=new QAction("Refresh",this);refreshAction->setShortcut(QKeySequence(Qt::Key_F5));refreshAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);addAction(refreshAction);connect(refreshAction,&QAction::triggered,this,&HomePage::refresh);
    connect(this,&QWidget::customContextMenuRequested,this,[this,refreshAction](const QPoint& pos){QMenu menu(this);if(!scan_status_->text().isEmpty())menu.addAction(scan_status_->text())->setEnabled(false);menu.addAction(refreshAction);auto* stop=menu.addAction("Stop scanning");stop->setEnabled(busy());connect(stop,&QAction::triggered,cancel_,&QPushButton::click);menu.exec(mapToGlobal(pos));});
    auto* content=new QWidget;content->setObjectName("homeStorageContent");
    devices_layout_=new QVBoxLayout(content);devices_layout_->setContentsMargins(0,0,0,0);devices_layout_->setSpacing(7);
    layout->addWidget(content,1);
    connect(cancel_,&QPushButton::clicked,this,[this]{
        scans_paused_=true;automatic_cycle_=false;startup_scan_.stop();rescan_.stop();
        const bool stopped=stop_scan();clear_deep(false);render();
        scan_status_->setText(stopped?"Automatic scanning stopped":"Stopping scan; termination not confirmed");
    });
    connect(&task_,&QProcess::started,this,[this]{
        if(mode_=="scan"){
            if(request_.isEmpty()||task_.write(request_)!=request_.size()){discarded_=true;task_.kill();}
            request_.fill(0);request_.clear();
        }
        task_.closeWriteChannel();
    });
    connect(&task_,&QProcess::readyReadStandardOutput,this,[this]{
        const auto chunk=task_.readAllStandardOutput();
        if(output_.size()+chunk.size()>static_cast<qsizetype>(dashboard_scan_stream::max_payload)){discarded_=true;task_.kill();scan_status_->setText("Response exceeded limit");return;}
        output_+=chunk;
    });
    connect(&task_,&QProcess::readyReadStandardError,this,[this]{
        const auto chunk=task_.readAllStandardError();
        scan_lines_.feed(std::string_view(chunk.constData(),static_cast<std::size_t>(chunk.size())),[this](bool snapshot,std::string_view payload){
            if(mode_!="scan"||discarded_||!quick_scan_authority::live(scan_generation_,scan_run_))return;
            const QByteArray bytes(payload.data(),static_cast<qsizetype>(payload.size()));
            if(!snapshot){
                bool ok=false;const auto count=bytes.toULongLong(&ok);
                const auto last=task_.property("scanVisited").toULongLong();
                if(ok&&count>=last&&count<=2000000){
                    task_.setProperty("scanVisited",QVariant::fromValue(count));
                    scan_status_->setText("Scanning");
                }
                return;
            }
            const auto report=QJsonDocument::fromJson(bytes).object();
            if(!report.value("complete").isBool()||report.value("complete").toBool()||!validate_scan_report(report))return;
            const auto roots=report.value("root_footprint").toObject();
            const auto previous=scan_result_.value("run_id").toString()==scan_run_?scan_result_.value("root_footprint").toObject():QJsonObject{};
            if(roots.isEmpty()||roots.size()<=previous.size())return;
            for(auto it=previous.begin();it!=previous.end();++it)if(roots.value(it.key())!=it.value())return;
            const auto volumes=report.value("volumes").toObject();
            for(auto it=volumes.begin();it!=volumes.end();++it)if(it.value().toObject().value("complete").toBool())return;
            if(!quick_scan_authority::live(scan_generation_,scan_run_))return;
            scan_result_=report;last_scan_time_="In progress";render();
            scan_status_->setText("Scanning");
        });
    });
    timeout_.setSingleShot(true);
    connect(&timeout_,&QTimer::timeout,this,[this]{discarded_=true;task_.kill();
        if(mode_=="scan")scan_status_->setText("Quick Scan reached its time limit");
        else scan_status_->setText("Storage request timed out; displayed values may be stale");});
    connect(&task_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
        finish(code==0&&status==QProcess::NormalExit);
    });
    connect(&task_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)finish(false);
    });
    access_monitor_.setInterval(1000);
    connect(&access_monitor_,&QTimer::timeout,this,[this]{
        if(!deep_generation_.isEmpty()&&!quick_scan_authority::content_active(deep_generation_)){clear_deep(true);automatic_cycle_=false;rescan_.stop();render();}
        if(scan_generation_.isEmpty()||(!busy()&&scan_result_.isEmpty()))return;
        if(!quick_scan_authority::active(scan_generation_)){
            const bool stopped=stop_scan();
            clear_scan_results();approved_.clear();scan_generation_.clear();scan_run_.clear();render();
            scan_status_->setText(stopped?"Scan access revoked":"Stopping scan; termination not confirmed");
        }
    });
    access_monitor_.start();
    startup_scan_.setSingleShot(true);
    connect(&startup_scan_,&QTimer::timeout,this,[this]{
        if(scans_paused_||!quick_scan_authority::automatic(quick_scan_authority::load()))return;
        if(busy()||deep_->busy()){startup_scan_.start(500);return;}
        automatic_cycle_=true;scan_authorized(true);
        if(!busy())finish_automatic_cycle();
    });
    rescan_.setSingleShot(true);rescan_.setInterval(15*60*1000);
    connect(&rescan_,&QTimer::timeout,this,[this]{queue_automatic_scan();});
    device_monitor_.setInterval(10000);
    connect(&device_monitor_,&QTimer::timeout,this,[this]{if(!busy()&&!deep_->busy()&&!automatic_cycle_)launch("storage",{"--storage-overview"});});
    render();
}
HomePage::~HomePage(){
    ++deep_serial_;deep_->cancel();
    QObject::disconnect(&task_,nullptr,this,nullptr);
    if(mode_=="scan")quick_scan_authority::release(scan_run_);
    if(task_.state()!=QProcess::NotRunning){task_.kill();task_.waitForFinished(1000);}
}
bool HomePage::busy()const{return task_.state()!=QProcess::NotRunning;}
void HomePage::launch(const QString& mode,const QStringList& arguments){
    if(busy())return;
    mode_=mode;discarded_=false;output_.clear();cancel_->setVisible(mode=="scan");
    scan_lines_.reset();task_.setProperty("scanVisited",QVariant::fromValue<qulonglong>(0));
    task_.setStandardErrorFile(QString());
    timeout_.start(mode=="scan"?75000:12000);
    task_.start(QCoreApplication::applicationFilePath(),arguments);
}
void HomePage::refresh(){
    if(busy())return;
    scan_status_->setText("Reading storage information...");
    launch("storage",{"--storage-overview"});
}
void HomePage::first_launch(){
    automatic_started_=true;device_monitor_.start();
    queue_automatic_scan();
}
void HomePage::configure(bool first){
    Q_UNUSED(first);
    startup_scan_.stop();
    if(open_access_)open_access_();
}
QWidget* HomePage::create_access_panel(QWidget* parent){
    auto candidates=quick_scan::locations();
    for(const auto& path:approved_)if(!candidates.contains(path,Qt::CaseInsensitive))candidates<<path;
#ifdef Q_OS_WIN
    for(const auto& item:quick_scan::devices()){
        const auto root=item.toObject().value("root").toString();
        if(quick_scan::fixed_path(root)&&!candidates.contains(root,Qt::CaseInsensitive))candidates<<root;
    }
#endif
    const auto current_grant=quick_scan_authority::load();
    auto* panel=new AccessPanel(candidates,approved_,quick_scan_authority::content_analysis(current_grant),parent);
    panel->on_save=[this,panel](const QStringList& selected,bool automatic){
        save_access(selected,automatic);
        panel->status->setText(scan_status_->text().isEmpty()?"Access saved":scan_status_->text());
    };
    panel->on_revoke=[this,panel]{revoke();
        panel->status->setText(scan_status_->text().isEmpty()?"Access revoked":scan_status_->text());
    };
    access_panel_=panel;
    return panel;
}
void HomePage::save_access(const QStringList& selected,bool automatic){
    if(selected.size()>quick_scan_authority::max_roots){scan_status_->setText("Too many scan locations");return;}
    if(selected.isEmpty()){scan_status_->setText("Choose at least one location");return;}
    QJsonObject bound;
#ifdef Q_OS_WIN
    for(const auto& path:selected){
        const auto identity=quick_scan::root_identity(path);
        if(identity.isEmpty()){scan_status_->setText("Could not verify selected volume");return;}
        bound.insert(path,identity);
    }
#endif
    revoke();
    if(busy()&&mode_=="scan")return;
    if(!quick_scan_authority::load().isEmpty()){scan_status_->setText("Could not replace prior access safely");return;}
    if(!quick_scan_authority::save(bound,!quick_scan_authority::qualification_profile()||automatic,automatic)){scan_status_->setText("Access preferences could not be saved");return;}
    approved_=bound.keys();scans_paused_=false;
    if(access_panel_){
        auto* panel=static_cast<AccessPanel*>(access_panel_.data());
        for(qsizetype i=0;i<panel->checks.size();++i)
            panel->checks[i]->setChecked(approved_.contains(panel->paths[i],Qt::CaseInsensitive));
        panel->automatic_choice->setChecked(automatic);
    }
    scan_status_->clear();
    queue_automatic_scan();
}
bool HomePage::access_dialog_self_test(){
    const auto candidates=quick_scan::locations();
    AccessPanel first(candidates,{},false);
    if(first.objectName()!="settingsPrivacy"||!first.revoke_button||first.allow_button->text()!="Save access"||
        first.automatic_choice->isChecked()||first.checks.size()!=candidates.size())return false;
    QStringList eligible;
    for(qsizetype i=0;i<first.checks.size();++i){
        auto* choice=first.checks[i];
        if(choice->accessibleDescription()!=QDir::toNativeSeparators(candidates[i])||choice->isChecked())return false;
        if(choice->isEnabled()){eligible<<candidates[i];choice->click();}
    }
    if(first.selected_folders()!=eligible||first.allow_button->isEnabled()!=!eligible.isEmpty())return false;
    for(auto* choice:first.checks)if(choice->isEnabled())choice->click();
    if(first.allow_button->isEnabled()||!first.selected_folders().isEmpty())return false;
    AccessPanel manage(candidates,candidates,false);
    if(!manage.revoke_button||manage.allow_button->text()!="Save access"||manage.automatic_choice->isChecked())return false;
    for(const auto* choice:manage.checks)if(choice->isEnabled()!=choice->isChecked())return false;
    manage.automatic_choice->click();
    if(!manage.automatic_choice->isChecked())return false;
    const QJsonObject legacy{{"roots",QJsonObject{{"C:/Pictures","fixture"}}}};
    auto consent=legacy;consent["automatic"]=true;
    if(quick_scan_authority::automatic(legacy)||!quick_scan_authority::automatic(consent)||quick_scan_authority::content_analysis(consent))return false;
    consent["content_analysis"]=true;if(!quick_scan_authority::content_analysis(consent))return false;
    consent["automatic"]=false;
    if(quick_scan_authority::automatic(consent)||quick_scan_authority::content_analysis(consent))return false;
    consent["automatic"]=true;consent["roots"]=QJsonObject{};
    return !quick_scan_authority::automatic(consent);
}
bool HomePage::stop_scan(){
    if(!busy()||mode_!="scan")return true;
    discarded_=true;quick_scan_authority::release(scan_run_);request_.fill(0);request_.clear();
#ifdef Q_OS_WIN
    const auto name=quick_scan_process::job_name(scan_run_);
    quick_scan_process::Handle job(name.empty()?nullptr:OpenJobObjectW(JOB_OBJECT_TERMINATE|JOB_OBJECT_QUERY,FALSE,name.c_str()));
    const auto classifier_name=quick_scan_process::classifier_job_name(scan_run_);
    quick_scan_process::Handle classifier(classifier_name.empty()?nullptr:OpenJobObjectW(JOB_OBJECT_TERMINATE|JOB_OBJECT_QUERY,FALSE,classifier_name.c_str()));
    if(job.h)TerminateJobObject(job.h,4);
    if(classifier.h)TerminateJobObject(classifier.h,4);
#endif
    task_.kill();
    if(!task_.waitForFinished(3000)
#ifdef Q_OS_WIN
        ||!quick_scan_process::drain_job(job.h,1000)||!quick_scan_process::drain_job(classifier.h,1000)
#endif
        ){
        scan_status_->setText("Stopping scan; termination not confirmed");return false;
    }
    return true;
}
void HomePage::revoke(){
    scans_paused_=true;automatic_cycle_=false;startup_scan_.stop();rescan_.stop();
    clear_deep(true);
    const bool cleared=quick_scan_authority::clear();
    const bool stopped=stop_scan();
    approved_.clear();scan_generation_.clear();scan_run_.clear();clear_scan_results();output_.clear();
    if(cleared&&access_panel_){
        auto* panel=static_cast<AccessPanel*>(access_panel_.data());
        for(auto* check:panel->checks)check->setChecked(false);
        panel->automatic_choice->setChecked(false);
    }
    render();
    scan_status_->setText(!cleared?"Could not persist access revocation":!stopped?"Stopping scan; termination not confirmed":"");
}
void HomePage::queue_automatic_scan(){
    if(scans_paused_||approved_.isEmpty()||!quick_scan_authority::automatic(quick_scan_authority::load()))return;
    rescan_.stop();startup_scan_.start(300);
}
void HomePage::finish_automatic_cycle(){
    automatic_cycle_=false;update_deep_controls();
    if(automatic_started_&&!scans_paused_&&quick_scan_authority::automatic(quick_scan_authority::load()))rescan_.start();
}
void HomePage::scan(){
    // Legacy application callers only queue the same automatic route.
    if(approved_.isEmpty()){configure();return;}
    queue_automatic_scan();
}
void HomePage::scan_authorized(bool automatic){
    if(busy()||deep_->busy()||approved_.isEmpty())return;
    // Both paths use the same identity checks, short-lived lease and worker.
    // Automatic execution additionally requires explicit stored startup consent.
    const auto grant=quick_scan_authority::load();
    if(automatic&&!quick_scan_authority::automatic(grant))return;
    if(grant.isEmpty()){approved_.clear();clear_scan_results();render();return;}
    const auto bound=grant.value("roots").toObject();
    QStringList roots;
    bool unavailable=false;
    for(const auto& root:approved_){
#ifdef Q_OS_WIN
        if(!quick_scan::allowed(root,bound.keys())||!quick_scan::fixed_path(root)||
            bound.value(root).toString()!=quick_scan::root_identity(root)){
            unavailable=true;continue;
        }
#else
        Q_UNUSED(root);return;
#endif
        roots<<root;
    }
    if(roots.isEmpty()){clear_scan_results();render();scan_status_->setText("Approved locations unavailable");return;}
    // Collapse nested selected folders so a file is not counted twice.
    QStringList distinct;
    for(const auto& root:roots){
        bool nested=false;
        for(const auto& other:roots)
            if(root.compare(other,Qt::CaseInsensitive)!=0&&root.startsWith(other+(other.endsWith('/')?QString():QString("/")),Qt::CaseInsensitive)){nested=true;break;}
        if(!nested)distinct<<root;
    }
    if(busy()||quick_scan_authority::load()!=grant)return;
    const auto request=quick_scan_authority::request(grant,distinct);
    if(request.isEmpty()||!quick_scan_authority::issue(request)){scan_status_->setText("Could not issue scan permission");return;}
    scan_generation_=request.value("generation").toString();scan_run_=request.value("run_id").toString();
    scan_requested_roots_=distinct;
    request_=QJsonDocument(request).toJson(QJsonDocument::Compact);
    // Do not blank an existing, same-grant snapshot while the next pass
    // starts. Incoming authenticated root snapshots replace it normally.
    if(scan_result_.value("generation").toString()!=scan_generation_){scan_result_={};last_scan_time_.clear();}
    else if(!scan_result_.isEmpty())last_scan_time_="Previous scan · refreshing";
    render();scan_status_->setText("Scanning...");
    scan_status_->setToolTip(unavailable?"Scanning available approved locations":"Scanning approved locations");
    launch("scan",{"--quick-scan"});
}
bool HomePage::validate_scan_report(const QJsonObject& report) const{
        const auto volumes=report.value("volumes").toObject();
        home_inventory_qt::Inventory inventory;
        bool valid=home_inventory_qt::aggregate(report,inventory)&&report.value("run_id").toString()==scan_run_&&report.value("generation").toString()==scan_generation_&&valid_types(report.value("types").toArray())&&report.value("complete").isBool()&&
            report.value("errors").toInteger(-1)>=0&&report.value("skipped").toInteger(-1)>=0&&
            report.value("large_files").toInteger(-1)>=0&&report.value("large_bytes").toInteger(-1)>=0&&quick_scan::valid_volume_distributions(report)&&storage_profile_qt::valid_volumes(report)&&storage_profile_qt::valid_footprints(report,scan_requested_roots_);
        for(auto it=volumes.begin();it!=volumes.end();++it){
            bool authorized=false;
            for(const auto& path:approved_)if(path.left(3).compare(it.key(),Qt::CaseInsensitive)==0){authorized=true;break;}
            valid=valid&&authorized&&!it.value().toObject().value("volume_id").toString().isEmpty()&&
#ifdef Q_OS_WIN
                it.value().toObject().value("volume_id").toString()==quick_scan::volume_key(it.key())&&
#endif

                valid_types(it.value().toObject().value("types").toArray())&&
                it.value().toObject().value("large_files").toInteger(-1)>=0&&
                it.value().toObject().value("large_bytes").toInteger(-1)>=0&&it.value().toObject().value("complete").isBool()&&quick_scan::valid_size_distribution(it.value().toObject());
        }
        if(!valid||!directory_footprint::valid(report.value("root_footprint").toObject()))return false;
#ifdef Q_OS_WIN
        const auto current_grant=quick_scan_authority::load();
        const auto current_roots=current_grant.value("roots").toObject();
        const auto published_roots=report.value("root_footprint").toObject();
        if(current_grant.value("generation").toString()!=scan_generation_)return false;
        for(auto it=published_roots.begin();it!=published_roots.end();++it){
            if(!current_roots.contains(it.key())||current_roots.value(it.key()).toString()!=quick_scan::root_identity(it.key())){
                return false;
            }
        }
#endif
        const auto visited=report.value("visited").toInteger(-1),elapsed=report.value("elapsed_ms").toInteger(-1);
        if(visited<0||visited>2000000||elapsed<0||elapsed>75000)return false;
        if(report.value("complete").toBool()){
            const auto roots=report.value("root_footprint").toObject();
            if(roots.size()!=scan_requested_roots_.size())return false;
            for(const auto& root:scan_requested_roots_)if(!roots.contains(root)||!roots.value(root).toObject().value("complete").toBool())return false;
        }
        return true;
}
void HomePage::finish(bool success){
    timeout_.stop();
    const auto tail=task_.readAllStandardOutput();
    if(output_.size()+tail.size()>static_cast<qsizetype>(dashboard_scan_stream::max_payload))discarded_=true;else output_+=tail;
    const auto response_payload=std::exchange(output_,QByteArray{});
    request_.fill(0);request_.clear();
    update_deep_controls();
    const bool automatic_metadata=mode_=="scan"&&automatic_cycle_;
    // Schedule after the process-finished handler returns, including partial or
    // failed metadata passes. Deep analysis independently verifies each root.
    if(automatic_metadata)QTimer::singleShot(0,this,[this]{
        if(!automatic_cycle_||scans_paused_)return;
        // Home is a metadata dashboard. Full-file decoding is not needed.
        finish_automatic_cycle();
    });
    const bool live=mode_!="scan"||quick_scan_authority::live(scan_generation_,scan_run_);
    if(mode_=="scan")quick_scan_authority::release(scan_run_);
    if(discarded_){if(mode_=="scan"){clear_scan_results();render();}return;}
    if(!live){
        clear_scan_results();render();scan_status_->setText("Scan access revoked");return;
    }
    const auto report=QJsonDocument::fromJson(response_payload).object();
    if(!success||response_payload.size()>static_cast<qsizetype>(dashboard_scan_stream::max_payload)||report.isEmpty()){
        if(mode_=="scan"){clear_scan_results();render();scan_status_->setText("Quick Scan failed; no results published");}
        else scan_status_->setText("Storage refresh failed; displayed values may be stale");
        return;
    }
    if(mode_=="storage"){
        const auto list=report.value("devices").toArray();
        if(!report.value("devices").isArray()||list.size()>26){scan_status_->setText("Storage information unavailable");return;}
        QJsonArray checked;
        for(const auto& item:list){
            const auto d=item.toObject();const auto capacity=d.value("capacity").toInteger(-1),free=d.value("free").toInteger(-1);
            if(!QRegularExpression("^[A-Z]:/$").match(d.value("root").toString()).hasMatch()||capacity<=0||free<0||free>capacity){
                scan_status_->setText("Storage information unavailable");return;
            }
            checked.append(d);
        }
        const auto prior_devices=devices_;
        const auto prior_selection=selected_volume_;
        bool results_invalidated=false;
        devices_=checked;
        if(!deep_generation_.isEmpty()){
            QJsonObject before,after;
            for(const auto& value:prior_devices){const auto d=value.toObject();before.insert(d.value("root").toString(),d.value("volume_id"));}
            for(const auto& value:devices_){const auto d=value.toObject();after.insert(d.value("root").toString(),d.value("volume_id"));}
            if(before!=after){clear_deep(false);results_invalidated=true;}
        }
        if(!selected_volume_.isEmpty()){
            bool remains=false;
            for(const auto& item:devices_)if(item.toObject().value("root").toString()==selected_volume_)remains=true;
            if(!remains)selected_volume_.clear();
        }
        const auto previous=scan_result_.value("volumes").toObject();
        for(auto it=previous.begin();it!=previous.end();++it){
            bool same=false;
            for(const auto& item:devices_){const auto d=item.toObject();
                if(d.value("root").toString()==it.key()&&d.value("volume_id")==it.value().toObject().value("volume_id")){same=true;break;}}
            if(!same){clear_scan_results();results_invalidated=true;scan_status_->setText("Storage changed; automatic scan pending");break;}
        }
        if(prior_devices!=devices_||results_invalidated||prior_selection!=selected_volume_)render();
        if(scan_status_->text()=="Reading storage information..."||scan_status_->text().startsWith("Storage refresh failed")||
            scan_status_->text().startsWith("Storage request timed out")||scan_status_->text()=="Storage information unavailable")scan_status_->clear();
        const auto nav_signature=[](const QJsonArray& volumes){
            QJsonArray result;
            for(const auto& item:volumes){
                const auto volume=item.toObject();
                result.append(QJsonObject{{"root",volume.value("root")},{"label",volume.value("label")},{"volume_id",volume.value("volume_id")}});
            }
            return result;
        };
        const bool volume_changed=nav_signature(prior_devices)!=nav_signature(devices_);
        if((volume_changed||prior_selection!=selected_volume_)&&navigation_changed_)navigation_changed_();
        if(automatic_started_&&volume_changed&&!automatic_cycle_)queue_automatic_scan();
    }else{
        if(!validate_scan_report(report)){
            clear_scan_results();render();scan_status_->setText("Invalid scan result; no results published");return;
        }
        scan_result_=report;
#ifdef Q_OS_WIN
        for(const auto& root:approved_)if(quick_scan_authority::load().value("roots").toObject().value(root).toString()!=quick_scan::root_identity(root)){
            scan_result_["complete"]=false;break;
        }
#endif
        last_scan_time_=QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm");
        const auto grant=quick_scan_authority::load();
        const auto scope=dashboard_history_qt::token(grant,devices_);
        if(!scope.isEmpty()&&scan_result_.value("complete").toBool())dashboard_history_qt::record(scope,scan_result_,grant,devices_);
        for(const auto& item:devices_){
            const auto drive=item.toObject().value("root").toString();
            const auto local_scope=dashboard_history_qt::token(grant,devices_,drive);
            if(!local_scope.isEmpty())dashboard_history_qt::record(local_scope,scan_result_,grant,devices_,drive);
        }
        render();
        scan_status_->setText(scan_result_.value("complete").toBool()?"Scan complete":"Partial scan");
        scan_status_->setToolTip(count_text(report.value("skipped").toInteger())+" excluded · "+count_text(report.value("errors").toInteger())+" unavailable");
    }
}
void HomePage::clear_scan_results(){
    scan_result_={};last_scan_time_.clear();
}
void HomePage::bind_actions(std::function<void()> library,std::function<void()> review,std::function<void()> access){
    open_library_=std::move(library);open_review_=std::move(review);open_access_=std::move(access);render();
}
void HomePage::set_review_summary(qint64 exact_groups,qint64 candidates,qint64 candidate_bytes){
    if(exact_groups_==exact_groups&&review_candidates_==candidates&&review_candidate_bytes_==candidate_bytes)return;
    exact_groups_=exact_groups;review_candidates_=candidates;review_candidate_bytes_=candidate_bytes;render();
}
void HomePage::select_volume(const QString& root){
    if(root==selected_volume_)return;
    if(!root.isEmpty()){
        bool found=false;
        for(const auto& item:devices_)if(item.toObject().value("root").toString()==root)found=true;
        if(!found)return;
    }
    selected_volume_=root;render();
}
void HomePage::show_large_files(){
    QDialog dialog(this);dialog.setWindowTitle("Large media files");dialog.setMinimumWidth(460);
    auto* content_layout=new QVBoxLayout(&dialog);content_layout->setContentsMargins(18,16,18,14);content_layout->setSpacing(10);
    content_layout->addWidget(plain_label("Media files of at least 1 GiB","pageTitle"));
    const auto selected=selected_volume_.isEmpty()?scan_result_:scan_result_.value("volumes").toObject().value(selected_volume_).toObject();
    auto* total=plain_label(selected.isEmpty()?"Not scanned":count_text(selected.value("large_files").toInteger())+" files  |  "+bytes_text(selected.value("large_bytes").toInteger()),"storageValue");
    content_layout->addWidget(total);
    for(const auto& item:devices_){
        const auto volume=item.toObject();const auto root=volume.value("root").toString();
        if(!selected_volume_.isEmpty()&&selected_volume_!=root)continue;
        const auto observed=scan_result_.value("volumes").toObject().value(root).toObject();
        auto* line=new QHBoxLayout;line->addWidget(plain_label(drive_name(volume)),1);
        line->addWidget(plain_label(observed.isEmpty()?"Not scanned":count_text(observed.value("large_files").toInteger())+"  |  "+bytes_text(observed.value("large_bytes").toInteger())));
        content_layout->addLayout(line);
    }
    auto* note=plain_label(selected.value("complete").toBool()?"Approved folders only. Logical file size; no individual file paths retained.":
        "Approved folders only. Results may be incomplete; no individual file paths retained.","storageSubtle");
    note->setWordWrap(true);content_layout->addWidget(note);
    auto* close=new QPushButton("Close");content_layout->addWidget(close,0,Qt::AlignRight);
    connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);dialog.exec();
}
void HomePage::open_approved_directory(const QString& path){
#ifdef Q_OS_WIN
    const auto roots=quick_scan_authority::load().value("roots").toObject();
    if(path.isEmpty()||!open_directory_||!quick_scan::fixed_path(path)||quick_scan::root_identity(path).isEmpty())return;
    for(auto it=roots.begin();it!=roots.end();++it){
        if(quick_scan::contains_path(it.key(),path)&&quick_scan::root_identity(it.key())==it.value().toString()){
            open_directory_(path);return;
        }
    }
#else
    Q_UNUSED(path);
#endif
}
void HomePage::update_deep_controls(){
    cancel_->setVisible(!scans_paused_&&(automatic_cycle_||deep_state_->running||(busy()&&mode_=="scan")));
}
void HomePage::clear_deep(bool purge){
    ++deep_serial_;deep_->cancel();deep_generation_.clear();*deep_state_=dashboard_evidence_qt::State{};
    if(purge)dashboard_evidence_qt::purge();
}
void HomePage::start_deep(){
    if(scans_paused_||!automatic_cycle_){finish_automatic_cycle();return;}
    if(busy()||deep_->busy()){QTimer::singleShot(500,this,[this]{if(automatic_cycle_)start_deep();});return;}
    const auto grant=quick_scan_authority::load();
    if(!quick_scan_authority::content_analysis(grant)){finish_automatic_cycle();return;}
    const auto roots=grant.value("roots").toObject();
    QJsonObject selected;
#ifdef Q_OS_WIN
    QJsonObject available;
    for(auto it=roots.begin();it!=roots.end();++it)
        if(quick_scan::fixed_path(it.key())&&quick_scan::root_identity(it.key())==it.value().toString())available.insert(it.key(),it.value());
    for(auto it=available.begin();it!=available.end();++it){
        bool nested=false;for(auto other=available.begin();other!=available.end();++other)
            if(other.key().compare(it.key(),Qt::CaseInsensitive)!=0&&quick_scan::contains_path(other.key(),it.key())){nested=true;break;}
        if(!nested)selected.insert(it.key(),it.value());
    }
#endif
    if(selected.isEmpty()){scan_status_->setText("No verified approved folders");finish_automatic_cycle();return;}
    if(quick_scan_authority::load()!=grant){finish_automatic_cycle();return;}
    startup_scan_.stop();clear_deep(false);const auto serial=deep_serial_;
    deep_generation_=grant.value("generation").toString();deep_state_->running=true;deep_state_->stage="Starting";
    if(!deep_->start(this,deep_generation_,selected,QCoreApplication::applicationDirPath(),[this,serial](dashboard_evidence_qt::State state){
        if(serial!=deep_serial_||!quick_scan_authority::content_active(deep_generation_))return;
        *deep_state_=std::move(state);
        // Home contains metadata-only panels. Do not rebuild them for every
        // background content-analysis update.
        if(!deep_state_->running){finish_automatic_cycle();render();}
    })){clear_deep(false);scan_status_->setText("Analysis could not start");finish_automatic_cycle();}
    render();
}
void HomePage::render(){
    clear_layout(devices_layout_);update_deep_controls();heading_->setText("Home");subtitle_->hide();
    const auto observed=scan_result_;const auto types=observed.value("types").toArray();const bool scanned=valid_types(types);
    auto* intro=new HomeIntroduction;devices_layout_->addWidget(intro,1);
    auto* grid=new QGridLayout;grid->setObjectName("homeDashboardMosaic");grid->setContentsMargins(0,0,0,0);grid->setSpacing(5);
    const auto panel=[&](int id,const QString& title,const QString& name,int row,int column,int rows,int columns){
        QVBoxLayout* layout{};auto* frame=dashboard_card(name,layout);frame->setProperty("dashboardPanel",id);
        section_heading(layout,title,DesktopGlyph::Files);grid->addWidget(frame,row,column,rows,columns);return layout;
    };
    auto* capacity=panel(1,"Storage capacity","storageCapacityPanel",0,0,1,12);
    qint64 total=0,free=0;QSet<QString> seen;
    constexpr int drivesPerPage=6;
    auto* drivePages=new QStackedWidget;drivePages->setObjectName("homeDrivePages");drivePages->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    QGridLayout* disks=nullptr;
    int r=0;
    for(const auto& item:devices_){
        const auto d=item.toObject();const auto bytes=d.value("capacity").toInteger(-1),available=d.value("free").toInteger(-1);
        const auto id=d.value("volume_id").toString();
        if(bytes<=0||available<0||available>bytes)continue;
        if(!id.isEmpty()&&!seen.contains(id)&&bytes<=std::numeric_limits<qint64>::max()-total){seen.insert(id);total+=bytes;free+=available;}
        if(r%drivesPerPage==0){
            auto* page=new QWidget;auto* vertical=new QVBoxLayout(page);vertical->setContentsMargins(0,0,0,0);vertical->setSpacing(0);
            disks=new QGridLayout;dashboard_rows(disks,3);disks->setColumnStretch(1,1);disks->setColumnStretch(4,1);
            vertical->addLayout(disks,1);drivePages->addWidget(page);
        }
        auto* name=plain_label(d.value("root").toString().left(2),"storageLegendValue");name->setToolTip(drive_name(d));
        auto* bar=new QProgressBar;bar->setObjectName("homeCapacityBar");bar->setRange(0,1000);bar->setTextVisible(false);bar->setFixedHeight(9);
        const auto fraction=static_cast<double>(bytes-available)/static_cast<double>(bytes);
        bar->setValue(qRound(fraction*1000));bar->setProperty("capacityPressure",fraction>=.9?"high":fraction>=.75?"medium":"normal");
        bar->setProperty("volumeRoot",d.value("root").toString());bar->setProperty("capacityBytes",QVariant::fromValue(bytes));bar->setProperty("freeBytes",QVariant::fromValue(available));
        bar->setToolTip(drive_name(d)+"\nCapacity: "+bytes_text(bytes)+"\nUsed: "+bytes_text(bytes-available)+"\nFree: "+bytes_text(available));
        const int slot=r%drivesPerPage,row=slot/2,col=(slot%2)*3;dashboard_row_label(name);disks->addWidget(name,row,col,Qt::AlignVCenter);dashboard_bar(disks,bar,row,col+1);auto* percent=plain_label(QString::number(100.*fraction,'f',1)+"%","storageLegendValue");dashboard_row_label(percent);disks->addWidget(percent,row,col+2,Qt::AlignRight|Qt::AlignVCenter);++r;
    }
    auto* facts=new QHBoxLayout;facts->setSpacing(4);
    const auto fact=[&](const QString& title,qint64 amount){auto* cell=new QVBoxLayout;cell->setSpacing(0);cell->addWidget(plain_label(title,"storageSubtle"));auto* number=plain_label(total?bytes_text(amount):QString("—"),"storageLegendValue");number->setProperty("metricName",title);cell->addWidget(number);facts->addLayout(cell,1);};
    fact("Capacity",total);fact("Used",total-free);fact("Free",free);
    auto* capacityBody=new QWidget;capacityBody->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    auto* capacityBodyLayout=new QVBoxLayout(capacityBody);capacityBodyLayout->setContentsMargins(0,0,0,0);capacityBodyLayout->setSpacing(4);
    capacityBodyLayout->addLayout(facts);if(r)capacityBodyLayout->addWidget(drivePages,1);else{delete drivePages;capacityBodyLayout->addWidget(plain_label("Capacity unavailable","storageSubtle"));capacityBodyLayout->addStretch(1);}
    capacity->addWidget(capacityBody,1);
    if(r>drivesPerPage){
        auto* header=capacity->itemAt(0)->widget();auto* line=static_cast<QHBoxLayout*>(header->layout());
        auto* back=new QToolButton;back->setObjectName("homeDrivePrevious");back->setText("‹");back->setToolTip("Previous drives");
        auto* forward=new QToolButton;forward->setObjectName("homeDriveNext");forward->setText("›");forward->setToolTip("Next drives");
        back->setFixedSize(20,20);forward->setFixedSize(20,20);
        auto* indicator=plain_label(QString(),"storageSubtle");indicator->setObjectName("homeDrivePageIndicator");
        const auto sync=[drivePages,back,forward,indicator]{const int current=drivePages->currentIndex();indicator->setText(QString("%1/%2").arg(current+1).arg(drivePages->count()));back->setEnabled(current>0);forward->setEnabled(current+1<drivePages->count());};
        connect(drivePages,&QStackedWidget::currentChanged,indicator,[sync](int){sync();});
        connect(back,&QToolButton::clicked,drivePages,[drivePages]{drivePages->setCurrentIndex(drivePages->currentIndex()-1);});
        connect(forward,&QToolButton::clicked,drivePages,[drivePages]{drivePages->setCurrentIndex(drivePages->currentIndex()+1);});
        line->addWidget(back);line->addWidget(indicator);line->addWidget(forward);sync();
    }


    auto* composition=panel(2,"Media composition","storageComposition",2,0,1,8);
    auto* chart=new QWidget;chart->setObjectName("storageDistributionChart");auto* body=new QHBoxLayout(chart);body->setContentsMargins(0,0,0,0);body->setSpacing(6);
    std::array<double,3> values{};qint64 media_bytes=0;bool size_known=true;
    if(scanned)for(int i=0;i<3;++i){const auto bytes=types[i].toObject().value("bytes").toInteger();values[static_cast<std::size_t>(i)]=static_cast<double>(bytes);if(bytes>std::numeric_limits<qint64>::max()-media_bytes)size_known=false;else media_bytes+=bytes;}
    auto* ring=new storage_charts::Distribution(values,scanned&&size_known?bytes_text(media_bytes):QString("—"),QString(),scanned,nullptr,storage_charts::home_media_category_colors);ring->setObjectName("homeMediaRing");ring->setMinimumSize(68,48);ring->setMaximumSize(144,144);body->addWidget(ring,1);
    auto* legend=new QGridLayout;dashboard_rows(legend);legend->setColumnStretch(1,1);
    const QStringList categories{"Images","Videos","Audio"};
    for(int i=0;i<3;++i){auto* swatch=new QFrame;swatch->setFixedSize(8,8);swatch->setStyleSheet("background:"+storage_charts::home_media_category_colors[static_cast<std::size_t>(i)].name()+";border-radius:4px;");
        const int row=i*2;legend->addWidget(swatch,row,0,2,1,Qt::AlignVCenter);auto* category=plain_label(categories[i],"storageSubtle");dashboard_row_label(category);legend->addWidget(category,row,1,2,1,Qt::AlignVCenter);
        auto* amount=plain_label(scanned?bytes_text(types[i].toObject().value("bytes").toInteger()):QString("—"),"storageLegendValue");amount->setObjectName("storageFamilyBytes"+QString::number(i));dashboard_row_label(amount);legend->addWidget(amount,row,2,2,1,Qt::AlignRight|Qt::AlignVCenter);
        auto* count=plain_label(scanned?count_text(types[i].toObject().value("files").toInteger()):QString("—"),"storageSubtle");count->setObjectName("storageFamilyCount"+QString::number(i));dashboard_row_label(count);legend->addWidget(count,row,3,2,1,Qt::AlignRight|Qt::AlignVCenter);}
    body->addLayout(legend,2);composition->addWidget(chart,1);
    chart->setToolTip(scanned&&size_known&&total>free?"Media density · "+QString::number(100.*static_cast<double>(media_bytes)/static_cast<double>(total-free),'f',1)+"%":"Media density unavailable");

    auto* formats=panel(3,"Format landscape","storageFileFormats",0,12,1,12);
    auto* map=new dashboard_charts_qt::FormatTreemap(observed);map->setMinimumHeight(62);formats->addWidget(map,1);
    auto* sizes=panel(4,"File size spectrum","storageSizePanel",2,8,1,8);
    auto* histogram=new QGridLayout;dashboard_rows(histogram);histogram->setColumnStretch(1,1);
    const QStringList bands{"<1 MiB","1–10 MiB","10–100 MiB","100 MiB–1 GiB","1–10 GiB","10 GiB+"};
    std::array<qint64,6> counts{},amounts{};qint64 count_total=0;
    const bool distribution=scanned&&quick_scan::valid_size_distribution(observed);
    if(distribution){const auto families=observed.value("size_distribution").toArray();for(const auto& value:families){const auto rows=value.toArray();for(int i=0;i<6;++i){
        const auto item=rows[i].toObject();const auto n=item.value("files").toInteger(),bytes=item.value("bytes").toInteger();counts[static_cast<std::size_t>(i)]+=n;count_total+=n;
        auto& sum=amounts[static_cast<std::size_t>(i)];if(sum>=0&&bytes<=std::numeric_limits<qint64>::max()-sum)sum+=bytes;else sum=-1;}}}
    for(int i=0;i<6;++i){const auto index=static_cast<std::size_t>(i);
        auto* b=plain_label(bands[i],"storageSubtle");dashboard_row_label(b);histogram->addWidget(b,i,0,Qt::AlignVCenter);
        auto* bar=new QProgressBar;bar->setObjectName("storageSizeBar");bar->setProperty("sizeBand",i+1);bar->setRange(0,1000);bar->setTextVisible(false);bar->setFixedHeight(8);bar->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        auto* n=plain_label(distribution?count_text(counts[index]):QString("—"),"storageLegendValue");n->setObjectName("storageBandCount"+QString::number(i+1));n->setAlignment(Qt::AlignRight|Qt::AlignVCenter);dashboard_row_label(n);histogram->addWidget(n,i,2,Qt::AlignRight|Qt::AlignVCenter);
        bar->setValue(count_total?qRound(1000.*static_cast<double>(counts[index])/static_cast<double>(count_total)):0);
        bar->setToolTip(bands[i]+"\n"+n->text()+" files\n"+(distribution?bytes_text(amounts[index]):QString("Not indexed")));dashboard_bar(histogram,bar,i,1);
    }
    auto* sizeBody=new QWidget;sizeBody->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);auto* sizeBodyLayout=new QVBoxLayout(sizeBody);sizeBodyLayout->setContentsMargins(0,0,0,0);sizeBodyLayout->setSpacing(0);sizeBodyLayout->addLayout(histogram,1);sizes->addWidget(sizeBody,1);
    QVBoxLayout* calendarLayout{};auto* calendarFrame=dashboard_card("storageAgePanel",calendarLayout);calendarFrame->setProperty("dashboardPanel",5);
    auto* calendarHeaderWidget=new QWidget;calendarHeaderWidget->setObjectName("homePanelHeader");calendarHeaderWidget->setFixedHeight(20);auto* calendarHeader=new QHBoxLayout(calendarHeaderWidget);calendarHeader->setContentsMargins(0,0,0,0);calendarHeader->setSpacing(4);
    auto* calendarTitle=plain_label("Media age","storageSection");calendarTitle->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);calendarHeader->addWidget(calendarTitle);calendarHeader->addStretch();
    auto* calendar=new home_visuals_qt::Plot(home_visuals_qt::Kind::Calendar,observed);
    auto* previous=new QToolButton;previous->setObjectName("homeCalendarPrevious");previous->setText("‹");previous->setToolTip("Previous year");
    auto* next=new QToolButton;next->setObjectName("homeCalendarNext");next->setText("›");next->setToolTip("Next year");
    auto* years=new QComboBox;years->setObjectName("homeCalendarYear");years->setAccessibleName("Media modification year");years->setFixedSize(80,20);previous->setFixedSize(20,20);next->setFixedSize(20,20);
    for(int y=calendar->latestYear();y>=calendar->earliestYear();--y)years->addItem(QString::number(y),y);
    const auto selected=calendar_year_?calendar_year_:calendar->latestYear();calendar->setYear(selected);years->setCurrentIndex(years->findData(calendar->year()));
    const auto sync=[this,calendar,years,previous,next]{calendar->setYear(years->currentData().toInt());calendar_year_=calendar->year();previous->setEnabled(years->currentIndex()+1<years->count());next->setEnabled(years->currentIndex()>0);};
    connect(years,qOverload<int>(&QComboBox::currentIndexChanged),calendar,[sync](int){sync();});
    connect(previous,&QToolButton::clicked,years,[years]{if(years->currentIndex()+1<years->count())years->setCurrentIndex(years->currentIndex()+1);});
    connect(next,&QToolButton::clicked,years,[years]{if(years->currentIndex()>0)years->setCurrentIndex(years->currentIndex()-1);});
    sync();calendarHeader->addWidget(previous);calendarHeader->addWidget(years);calendarHeader->addWidget(next);
    calendarLayout->addWidget(calendarHeaderWidget);calendarLayout->addWidget(calendar,1);grid->addWidget(calendarFrame,1,0,1,24);
    auto* folders=fixed_footprint_panel(observed,[this](const QString& path){open_approved_directory(path);},6,true);grid->addWidget(folders,2,16,1,8);
    for(int i=0;i<24;++i)grid->setColumnStretch(i,1);
    grid->setRowStretch(0,4);grid->setRowStretch(1,4);grid->setRowStretch(2,5);
    devices_layout_->addLayout(grid,3);
}
bool HomePage::storage_dashboard_self_test(){
    HomePage page;
    const auto failed=[&page](int line,const char* check,const QString& detail=QString()){
        std::fprintf(stderr,"Home dashboard self-test failed at home.cpp:%d (%s) window=%dx%d\n",line,check,page.width(),page.height());
        if(!detail.isEmpty())std::fprintf(stderr,"%s\n",qPrintable(detail));
        std::fflush(stderr);return false;
    };
    for(int i=0;i<9;++i){
        const auto root=QString(QChar(static_cast<char16_t>('J'+i)))+":/";
        page.devices_.append(QJsonObject{{"root",root},{"label","Fixture"},{"capacity",1000+i},{"free",250+i},{"volume_id",QString("fixture-%1").arg(i)},{"filesystem","NTFS"}});
    }
    quick_scan::Totals fixture;fixture.reference_time=storage_profile::day*155000;
    fixture.folder_files.push_back(0);fixture.folder_slot=0;
    fixture.add("first.png",100,fixture.reference_time-storage_profile::day,0,4096,1,true);
    fixture.add("second.mp4",quick_scan::gib,fixture.reference_time-800*storage_profile::day,2,static_cast<qint64>(quick_scan::gib),0x200,true);
    fixture.add("third.flac",0,0,6,0,0,true);
    const QJsonObject root{{"types",fixture.json().value("types")},{"complete",true},{"inventory",fixture.inventory_json()}};
    home_inventory_qt::Inventory inventory;
    if(!home_inventory_qt::parse(root,inventory)||inventory.files!=3||inventory.calendar[1]!=1||inventory.calendar[2]!=0||
        inventory.depth[0]!=1||inventory.depth[2]!=1||inventory.depth[6]!=1||inventory.density[1]!=1||
        inventory.logical!=quick_scan::gib+100||inventory.allocated!=quick_scan::gib+4096||inventory.attributes[0]!=1||inventory.attributes[2]!=1||
        inventory.exceptions[0]!=1||inventory.exceptions[1]!=1)return failed(__LINE__,"inventory totals");
    if(!inventory.dated_complete||inventory.dated.size()!=2)return failed(__LINE__,"dated inventory");
    home_inventory_qt::Inventory older;if(!older.add(0,20,fixture.reference_time-800*storage_profile::day,fixture.reference_time,20,0,true,1)||older.dated.size()!=1||home_inventory_qt::sum(older.calendar)!=0)return failed(__LINE__,"historic inventory");
    auto invalid=root;auto corrupted=invalid.value("inventory").toObject();corrupted["files"]=4;invalid["inventory"]=corrupted;
    if(home_inventory_qt::parse(invalid,inventory))return failed(__LINE__,"reject invalid inventory");
    // Every root in a real scan has a complete inventory, including roots
    // containing zero media files. Use the same producer and reference day
    // for all fixture roots; a types-only root must not pass validation.
    auto report=fixture.json();
    QJsonObject footprint{{"E:/Fixture",root}};
    quick_scan::Totals emptyFixture;emptyFixture.reference_time=fixture.reference_time;
    const QJsonObject emptyRoot{{"types",emptyFixture.json().value("types")},{"complete",true},{"inventory",emptyFixture.inventory_json()}};
    home_inventory_qt::Inventory emptyInventory;
    if(!home_inventory_qt::parse(emptyRoot,emptyInventory)||emptyInventory.files!=0||emptyInventory.reference_day!=inventory.reference_day)
        return failed(__LINE__,"valid zero-media root fixture");
    for(int i=0;i<5;++i)footprint.insert(QString("E:/Empty%1").arg(i),emptyRoot);
    report["root_footprint"]=footprint;
    home_inventory_qt::Inventory combined;
    if(!home_inventory_qt::aggregate(report,combined)||combined.files!=inventory.files||
        combined.reference_day!=inventory.reference_day||combined.calendar!=inventory.calendar||
        !combined.dated_complete||combined.dated.size()!=inventory.dated.size())
        return failed(__LINE__,"complete multi-root calendar fixture");
    auto invalidReport=report;auto invalidFootprint=footprint;
    auto incompleteRoot=emptyRoot;incompleteRoot.remove("inventory");
    invalidFootprint.insert("E:/Empty0",incompleteRoot);invalidReport["root_footprint"]=invalidFootprint;
    if(home_inventory_qt::aggregate(invalidReport,combined))return failed(__LINE__,"reject incomplete root inventory");
    auto global=report;global["volumes"]=QJsonObject{{"E:/",report}};page.scan_result_=global;page.calendar_year_=0;page.render();
    if(page.heading_->text()!="Home"||page.findChild<QWidget*>("storageScanCoverage")||page.findChild<QWidget*>("storageWorkspaceActions")||
        !page.findChildren<QTabWidget*>().isEmpty()||page.findChildren<QComboBox*>().size()!=1||!page.findChild<QFrame*>("homeIntroduction"))return failed(__LINE__,"Home navigation and controls");
    auto* pages=page.findChild<QStackedWidget*>("homeDrivePages");auto* driveNext=page.findChild<QToolButton*>("homeDriveNext");auto* drivePrevious=page.findChild<QToolButton*>("homeDrivePrevious");
    if(!pages||pages->count()!=2||!driveNext||!drivePrevious||!driveNext->isEnabled()||drivePrevious->isEnabled())return failed(__LINE__,"drive paging controls");
    QSet<QString> displayedDrives;for(const auto* bar:page.findChildren<QProgressBar*>("homeCapacityBar"))displayedDrives.insert(bar->property("volumeRoot").toString());
    if(displayedDrives.size()!=page.devices_.size())return failed(__LINE__,"drive count");
    for(const auto& device:page.devices_)if(!displayedDrives.contains(device.toObject().value("root").toString()))return failed(__LINE__,"drive coverage");
    driveNext->click();if(pages->currentIndex()!=1||driveNext->isEnabled()||!drivePrevious->isEnabled())return failed(__LINE__,"next drive page");drivePrevious->click();
    const auto* mosaic=page.findChild<QGridLayout*>("homeDashboardMosaic");if(!mosaic||mosaic->count()!=6)return failed(__LINE__,"six dashboard panels");
    const std::array<std::array<int,4>,6> expected{{{0,0,1,12},{2,0,1,8},{0,12,1,12},{2,8,1,8},{1,0,1,24},{2,16,1,8}}};
    QSet<int> ids;
    for(int i=0;i<mosaic->count();++i){const auto* widget=mosaic->itemAt(i)->widget();if(!widget)return failed(__LINE__,"panel widget");
        const auto id=widget->property("dashboardPanel").toInt();if(id<1||id>6||ids.contains(id))return failed(__LINE__,"unique panel ID");ids.insert(id);
        std::array<int,4> actual{};mosaic->getItemPosition(i,&actual[0],&actual[1],&actual[2],&actual[3]);if(actual!=expected[static_cast<std::size_t>(id-1)])return failed(__LINE__,"panel position",QString("panel=%1").arg(id));}
    auto* yearBox=page.findChild<QComboBox*>("homeCalendarYear");auto* heat=page.findChild<QWidget*>("storageAgeHeatmap");if(!yearBox||!heat||heat->property("calendarYear").toInt()!=yearBox->currentData().toInt())return failed(__LINE__,"calendar year");
    auto* previous=page.findChild<QToolButton*>("homeCalendarPrevious");auto* next=page.findChild<QToolButton*>("homeCalendarNext");
    const auto referenceDate=QDate(1601,1,1).addDays(static_cast<qint64>(inventory.reference_day));
    const int latestExpected=referenceDate.year();
    const int earliestExpected=referenceDate.addDays(-800).year();
    const int expectedYears=latestExpected-earliestExpected+1;
    if(!previous||!next||expectedYears<3||yearBox->count()!=expectedYears||
        yearBox->currentIndex()!=0||yearBox->currentData().toInt()!=latestExpected||
        yearBox->itemData(yearBox->count()-1).toInt()!=earliestExpected||
        !previous->isEnabled()||next->isEnabled())
        return failed(__LINE__,"calendar paging",QString("years=%1 expected=%2 current=%3 expectedLatest=%4 earliest=%5 expectedEarliest=%6 previous=%7 next=%8").arg(yearBox->count()).arg(expectedYears).arg(yearBox->currentData().toInt()).arg(latestExpected).arg(yearBox->itemData(yearBox->count()-1).toInt()).arg(earliestExpected).arg(previous&&previous->isEnabled()).arg(next&&next->isEnabled()));
    const int latest=yearBox->currentData().toInt();previous->click();if(heat->property("calendarYear").toInt()!=latest-1||!next->isEnabled())return failed(__LINE__,"previous calendar year");
    yearBox->setCurrentIndex(yearBox->count()-1);if(previous->isEnabled()||heat->property("calendarYear").toInt()!=yearBox->currentData().toInt())return failed(__LINE__,"calendar year");
    yearBox->setCurrentIndex(0);if(next->isEnabled()||heat->property("calendarYear").toInt()!=latest)return failed(__LINE__,"latest calendar year");
    page.resize(1440,900);page.show();QCoreApplication::processEvents();
    const auto* intro=page.findChild<QFrame*>("homeIntroduction");const auto* area=page.findChild<QWidget*>("homeStorageContent");
    if(!intro||!area||intro->height()*100<area->height()*22||intro->height()*100>area->height()*28)return failed(__LINE__,"intro height share",QString("intro=%1 area=%2").arg(intro?intro->height():-1).arg(area?area->height():-1));
    if(intro->geometry().bottom()>=mosaic->geometry().top()||mosaic->geometry().bottom()>area->height())return failed(__LINE__,"dashboard bounds");
    QHash<int,int> rowTitleY;
    for(int i=0;i<mosaic->count();++i){
        auto* frame=mosaic->itemAt(i)->widget();if(!frame)return failed(__LINE__,"panel frame");
        auto* header=frame->findChild<QWidget*>("homePanelHeader");if(!header||header->height()!=20)return failed(__LINE__,"panel header height");
        int row{},col{},rows{},cols{};mosaic->getItemPosition(i,&row,&col,&rows,&cols);
        const int y=header->mapTo(&page,QPoint(0,0)).y();if(rowTitleY.contains(row)&&rowTitleY.value(row)!=y)return failed(__LINE__,"aligned panel titles");rowTitleY.insert(row,y);
    }
    const auto aligned_rows=[&]{
        const auto sizeBars=page.findChildren<QProgressBar*>("storageSizeBar");
        const auto footprintBars=page.findChildren<QProgressBar*>("homeFootprintBar");
        if(sizeBars.size()!=6||footprintBars.size()!=6)return failed(__LINE__,"six aligned bar fixtures",QString("size=%1 footprint=%2").arg(sizeBars.size()).arg(footprintBars.size()));
        for(int row=0;row<6;++row){
            const QProgressBar* sizeBar=nullptr;const QProgressBar* footprintBar=nullptr;
            for(auto* bar:sizeBars)if(bar->property("sizeBand").toInt()==row+1)sizeBar=bar;
            for(auto* bar:footprintBars)if(bar->property("homeDataRow").toInt()==row)footprintBar=bar;
            if(!sizeBar||!footprintBar||sizeBar->width()<=0||footprintBar->width()<=0)return failed(__LINE__,"visible bar geometry",QString("row=%1 sizeWidth=%2 footprintWidth=%3").arg(row).arg(sizeBar?sizeBar->width():-1).arg(footprintBar?footprintBar->width():-1));
            const int sizeY=sizeBar->mapTo(&page,QPoint(0,sizeBar->height()/2)).y();const int footprintY=footprintBar->mapTo(&page,QPoint(0,footprintBar->height()/2)).y();
            if(qAbs(sizeY-footprintY)>1)return failed(__LINE__,"aligned bar centers",QString("row=%1 sizeY=%2 footprintY=%3").arg(row).arg(sizeY).arg(footprintY));
        }
        QHash<int,QRect> rowBounds;
        for(int i=0;i<mosaic->count();++i){
            int row{},col{},rows{},cols{};mosaic->getItemPosition(i,&row,&col,&rows,&cols);
            const auto* panel=mosaic->itemAt(i)->widget();
            const auto bounds=QRect(panel->mapTo(&page,QPoint()),panel->size());
            if(rowBounds.contains(row)&&(rowBounds.value(row).top()!=bounds.top()||rowBounds.value(row).bottom()!=bounds.bottom()))return failed(__LINE__,"aligned panel bounds",QString("row=%1 top=%2 bottom=%3").arg(row).arg(bounds.top()).arg(bounds.bottom()));
            rowBounds.insert(row,bounds);
        }
        return true;
    };
    if(!aligned_rows())return false;
    page.resize(1100,650);QCoreApplication::processEvents();
    if(!aligned_rows())return false;
    const QStringList plots{"storageAgeHeatmap"};
    for(const auto& name:plots){auto* plot=page.findChild<QWidget*>(name);if(!plot||plot->accessibleDescription()=="Not indexed"||plot->grab().isNull())return failed(__LINE__,"calendar plot rendering");}
    if(page.findChild<QWidget*>("storageAverageMediaSize")||page.findChild<QWidget*>("storageLargeMediaImpact")||page.findChild<QWidget*>("storageDirectoryDepth")||page.findChild<QWidget*>("storageFolderDensity"))return failed(__LINE__,"removed panels absent");
    const auto* content=page.findChild<QWidget*>("homeStorageContent");
    if(!content||page.height()>650||content->geometry().bottom()>page.height())return failed(__LINE__,"compact dashboard bounds",QString("contentBottom=%1 minimumHeight=%2").arg(content?content->geometry().bottom():-1).arg(page.minimumSizeHint().height()));
    page.clear_scan_results();return page.scan_result_.isEmpty()||failed(__LINE__,"privacy reset");
}

bool HomePage::volume_utilization_e2e(){
#ifdef Q_OS_WIN
    // Run the normal QProcess storage acquisition and Home rendering path,
    // without authorizing or scanning any user media.
    if(busy())return false;
    refresh();
    QEventLoop loop;QTimer poll,deadline;deadline.setSingleShot(true);
    connect(&poll,&QTimer::timeout,&loop,[this,&loop]{if(!busy())loop.quit();});
    connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
    poll.start(20);deadline.start(15000);if(busy())loop.exec();poll.stop();deadline.stop();
    if(busy()||devices_.isEmpty())return false;
    const auto metric=[this](const QString& name)->QString{
        for(const auto* label:findChildren<QLabel*>())if(label->property("metricName").toString()==name)return label->text();
        return {};
    };
    QSet<QString> identities;QJsonArray observations;
    qint64 total_capacity=0,total_free=0;
    for(const auto& item:devices_){
        const auto v=item.toObject();const auto drive=v.value("root").toString();
        const auto cap=v.value("capacity").toInteger(-1),free=v.value("free").toInteger(-1);
        const auto native=QDir::toNativeSeparators(drive).toStdWString();
        ULARGE_INTEGER available{},capacity{},actual_free{};
        if(!GetDiskFreeSpaceExW(native.c_str(),&available,&capacity,&actual_free)||cap<=0||free<0||free>cap||
            capacity.QuadPart!=static_cast<quint64>(cap)||actual_free.QuadPart>capacity.QuadPart)return false;
        const auto delta=std::abs(static_cast<long double>(free)-static_cast<long double>(actual_free.QuadPart));
        // The disk can change between the worker and independent observation.
        if(delta>std::max<long double>(64.0L*1024*1024,static_cast<long double>(cap)/100))return false;
        const auto id=v.value("volume_id").toString();
        if(!id.isEmpty()&&id!=quick_scan::volume_key(drive))return false;
        if(!id.isEmpty()&&!identities.contains(id)){
            if(cap>std::numeric_limits<qint64>::max()-total_capacity||free>std::numeric_limits<qint64>::max()-total_free)return false;
            identities.insert(id);total_capacity+=cap;total_free+=free;
        }
        bool visible=false;for(const auto* bar:findChildren<QProgressBar*>("homeCapacityBar"))if(bar->property("volumeRoot").toString()==drive){
            visible=true;if(bar->property("capacityBytes").toLongLong()!=cap||bar->property("freeBytes").toLongLong()!=free||bar->value()!=qRound(1000.*static_cast<double>(cap-free)/static_cast<double>(cap)))return false;}
        if(!visible)return false;
        observations.append(QJsonObject{{"root",drive},{"capacity",cap},{"free_snapshot",free},{"free_oracle",static_cast<qint64>(actual_free.QuadPart)},
            {"volume_id_available",!id.isEmpty()},{"visible_capacity_bar",visible}});
    }
    QCoreApplication::processEvents();
    if(!total_capacity||metric("Capacity")!=bytes_text(total_capacity)||metric("Used")!=bytes_text(total_capacity-total_free)||metric("Free")!=bytes_text(total_free))return false;
    const auto destination=qEnvironmentVariable("MEDIA_DASHBOARD_EVIDENCE_DIR");
    if(destination.isEmpty()||!QDir().mkpath(destination))return false;
    const QDir directory(destination);
    if(!grab().save(directory.filePath("01_volume_utilization.png")))return false;
    const auto report=QJsonDocument(QJsonObject{{"case","01_volume_utilization"},{"operation","normal storage refresh and volume selection"},
        {"volumes",observations},{"unique_identified_volumes",static_cast<qint64>(identities.size())},
        {"capacity",total_capacity},{"free",total_free},{"ui_capacity",metric("Capacity")},{"ui_used",metric("Used")},{"ui_free",metric("Free")}}).toJson(QJsonDocument::Indented);
    QSaveFile evidence(directory.filePath("01_volume_utilization.json"));
    return evidence.open(QIODevice::WriteOnly)&&evidence.write(report)==report.size()&&evidence.commit();
#else
    return false;
#endif
}

#ifdef MEDIA_DASHBOARD_QUALIFICATION
bool HomePage::metadata_dashboard_e2e(const QString& name){
#ifdef Q_OS_WIN
    const QStringList cases{"02_media_composition","03_file_size_distribution","04_file_format_ranking","05_directory_footprint","06_media_age_heatmap","21_media_density"};
    if(!cases.contains(name)||!quick_scan_authority::qualification_profile()||!quick_scan_authority::load().isEmpty()||busy())return false;
    const auto destination=qEnvironmentVariable("MEDIA_DASHBOARD_EVIDENCE_DIR");
    if(destination.isEmpty()||!QDir().mkpath(destination))return false;
    const QDir evidence_dir(destination);
    const auto fail=[&](const QString& reason){
        QSaveFile evidence(evidence_dir.filePath(name+".failure.txt"));
        if(evidence.open(QIODevice::WriteOnly)){
            const auto bytes=(reason+"\n"+scan_status_->text()+"\n").toUtf8();
            if(evidence.write(bytes)==bytes.size())evidence.commit();
        }
        return false;
    };
    const auto wait=[this](int milliseconds){
        QEventLoop loop;QTimer poll,deadline;deadline.setSingleShot(true);
        connect(&poll,&QTimer::timeout,&loop,[this,&loop]{if(!busy())loop.quit();});
        connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
        poll.start(20);deadline.start(milliseconds);if(busy())loop.exec();
        return !busy();
    };
    // Place generated sparse files in the private test output tree, not the
    // user's Downloads, AppData, system directories or any media library.
    QTemporaryDir fixture(evidence_dir.filePath("fixture-XXXXXX")),outside(evidence_dir.filePath("outside-XXXXXX"));
    if(!fixture.isValid()||!outside.isValid()||!QDir(fixture.path()).mkdir("nested"))return fail("Fixture workspace");
    const auto root=QDir::cleanPath(QDir::fromNativeSeparators(fixture.path()));
    if(quick_scan::root_identity(root).isEmpty())return fail("Fixture root is not eligible for normal consent");
    FILETIME now{};GetSystemTimeAsFileTime(&now);
    const auto reference=(static_cast<quint64>(now.dwHighDateTime)<<32)|now.dwLowDateTime;
    struct FixtureFile{QString path;quint64 size;int family;int band;int age;unsigned days;};
    constexpr quint64 MiB=1024ull*1024,GiB=1024ull*MiB;
    const QList<FixtureFile> inputs{
        {"first.PNG",11,0,0,0,1},{"nested/edge.jpg",MiB-1,0,0,1,14},
        {"nested/exact.jpg",MiB,0,1,2,45},{"ten.webp",10*MiB,0,2,3,200},
        {"hundred.png",100*MiB,0,3,4,500},{"big.png",GiB,0,4,5,1200},
        {"clip.mp4",17,1,0,0,1},{"nested/ten.webm",10*MiB-1,1,1,1,14},
        {"nested/hundred.mp4",100*MiB-1,1,2,2,45},{"huge.mp4",10*GiB,1,5,5,1200},
        {"song.flac",23,2,0,0,1},{"nested/one.wav",GiB-1,2,3,3,200},
        {"nested/ten.flac",10*GiB-1,2,4,4,500},{"zero.aac",0,2,0,0,1}
    };
    const auto make_file=[&](const QString& path,quint64 size,unsigned days){
        const auto native=QDir::toNativeSeparators(path).toStdWString();
        const quick_scan::Handle file(CreateFileW(native.c_str(),GENERIC_WRITE|FILE_WRITE_ATTRIBUTES,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(file.value==INVALID_HANDLE_VALUE)return false;
        if(size>=MiB){DWORD transferred{};if(!DeviceIoControl(file.value,FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&transferred,nullptr))return false;}
        LARGE_INTEGER extent{};extent.QuadPart=static_cast<LONGLONG>(size);
        if(!SetFilePointerEx(file.value,extent,nullptr,FILE_BEGIN)||!SetEndOfFile(file.value))return false;
        const auto timestamp=reference-static_cast<quint64>(days)*86400ull*10000000ull;
        FILETIME modified{static_cast<DWORD>(timestamp),static_cast<DWORD>(timestamp>>32)};
        return SetFileTime(file.value,nullptr,nullptr,&modified)!=FALSE;
    };
    std::array<std::array<quint64,6>,3> expected_files{},expected_bytes{};
    std::array<std::array<quint64,7>,3> age_files{},age_bytes{};
    QHash<QString,quint64> format_bytes,format_files;quint64 total_bytes=0;
    for(const auto& item:inputs){
        if(!make_file(fixture.filePath(item.path),item.size,item.days))return fail("Cannot create sparse metadata fixture");
        const auto family=static_cast<std::size_t>(item.family),band=static_cast<std::size_t>(item.band),age=static_cast<std::size_t>(item.age);
        ++expected_files[family][band];expected_bytes[family][band]+=item.size;
        ++age_files[family][age];age_bytes[family][age]+=item.size;
        const auto suffix="."+QFileInfo(item.path).suffix().toUpper();
        ++format_files[suffix];format_bytes[suffix]+=item.size;total_bytes+=item.size;
    }
    if(!make_file(fixture.filePath("ignored.txt"),73,1)||!make_file(fixture.filePath("hidden.png"),79,1)||
        !make_file(outside.filePath("outside.png"),83,1))return fail("Negative fixture");
    const auto hidden=QDir::toNativeSeparators(fixture.filePath("hidden.png")).toStdWString();
    if(!SetFileAttributesW(hidden.c_str(),FILE_ATTRIBUTE_HIDDEN))return fail("Hidden fixture");
    // Scope revocation and fixture cleanup happen even after a failed assertion.
    struct Cleanup{std::function<void()> fn;~Cleanup(){fn();}} cleanup{[this,&hidden]{revoke();SetFileAttributesW(hidden.c_str(),FILE_ATTRIBUTE_NORMAL);}};
    refresh();if(!wait(15000)||devices_.isEmpty())return fail("Real storage refresh failed");
    save_access({root},false);
    if(!approved_.contains(root)||quick_scan_authority::load().value("roots").toObject().size()!=1)return fail("Normal consent path failed");
    scan_authorized(false);
    if(!wait(75000)||scan_result_.isEmpty()||!scan_result_.value("complete").toBool())return fail("Real restricted scan incomplete");
    const auto report=scan_result_;
    home_inventory_qt::Inventory measured;
    if(!home_inventory_qt::aggregate(report,measured))return fail("Inventory validation");
    home_inventory_qt::Inventory expected_inventory;
    const auto midnight=measured.reference_day*home_inventory_qt::day_ticks;
    // Use the scan day and independently observed file attributes and allocation.
    // All fixture modifications are at least a day old.
    quint64 root_files=0,nested_files=0;
    for(const auto& input:inputs){
        const auto native=QDir::toNativeSeparators(fixture.filePath(input.path)).toStdWString();
        const quick_scan::Handle file(CreateFileW(native.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        FILE_STANDARD_INFO standard{};BY_HANDLE_FILE_INFORMATION info{};
        if(file.value==INVALID_HANDLE_VALUE||!GetFileInformationByHandleEx(file.value,FileStandardInfo,&standard,sizeof(standard))||!GetFileInformationByHandle(file.value,&info))return fail("Independent inventory oracle");
        const auto modified=(static_cast<quint64>(info.ftLastWriteTime.dwHighDateTime)<<32)|info.ftLastWriteTime.dwLowDateTime;
        const bool nested=input.path.startsWith("nested/");if(nested)++nested_files;else ++root_files;
        if(!expected_inventory.add(nested?1u:0u,input.size,modified,midnight,standard.AllocationSize.QuadPart,info.dwFileAttributes,true,static_cast<unsigned>(input.family)+1u))return fail("Inventory oracle overflow");
    }
    expected_inventory.folder(root_files);expected_inventory.folder(nested_files);
    if(home_inventory_qt::json(expected_inventory)!=home_inventory_qt::json(measured))return fail("Inventory calendar, depth, density, allocation, attributes or exceptions differ from independent oracle");
    if(!quick_scan::valid_volume_distributions(report)||!storage_profile_qt::valid_volumes(report)||
        !storage_profile_qt::valid_footprints(report,QStringList{root}))return fail("Published result validation");
    const auto families=report.value("size_distribution").toArray();
    for(std::size_t family=0;family<3;++family){
        const auto bands=families[static_cast<qsizetype>(family)].toArray();
        for(std::size_t band=0;band<6;++band){
            const auto row=bands[static_cast<qsizetype>(band)].toObject();
            if(row.value("files").toInteger()!=static_cast<qint64>(expected_files[family][band])||
                row.value("bytes").toInteger()!=static_cast<qint64>(expected_bytes[family][band]))return fail("Real size distribution oracle mismatch");
        }
    }
    QCoreApplication::processEvents();
    if(!findChild<QWidget*>("storageDistributionChart"))return fail("Real volume navigation");
    if(name=="02_media_composition"){
        for(std::size_t family=0;family<3;++family){
            quint64 count=0,amount=0;for(std::size_t band=0;band<6;++band){count+=expected_files[family][band];amount+=expected_bytes[family][band];}
            const auto* count_label=findChild<QLabel*>("storageFamilyCount"+QString::number(static_cast<int>(family)));
            const auto* bytes_label=findChild<QLabel*>("storageFamilyBytes"+QString::number(static_cast<int>(family)));
            if(!count_label||!bytes_label||count_label->text()!=count_text(static_cast<qint64>(count))||bytes_label->text()!=bytes_text(static_cast<qint64>(amount)))return fail("Composition display differs from oracle");
        }
    }else if(name=="03_file_size_distribution"){
        quint64 count_total=0;
        for(const auto& family:expected_files)for(const auto count:family)count_total+=count;
        for(int band=0;band<6;++band){
            quint64 count=0,amount=0;
            for(std::size_t family=0;family<3;++family)for(int source=band;source<band+1;++source){
                count+=expected_files[family][static_cast<std::size_t>(source)];amount+=expected_bytes[family][static_cast<std::size_t>(source)];}
            const auto* n=findChild<QLabel*>("storageBandCount"+QString::number(band+1));
            
            const auto* bar=[this,band]()->QProgressBar*{for(auto* x:findChildren<QProgressBar*>("storageSizeBar"))if(x->property("sizeBand").toInt()==band+1)return x;return nullptr;}();
            const auto expected=count_total?qRound(1000.0*static_cast<double>(count)/static_cast<double>(count_total)):0;
            if(!n||!bar||n->text()!=count_text(static_cast<qint64>(count))||!bar->toolTip().contains(bytes_text(static_cast<qint64>(amount)))||bar->value()!=expected)return fail("Rendered histogram oracle");
        }
    }else if(name=="04_file_format_ranking"){
        auto* chart=dynamic_cast<dashboard_charts_qt::FormatTreemap*>(findChild<QWidget*>("storageFormatTreemap"));
        if(!chart||chart->grab().isNull())return fail("Format ranking paint");
        for(auto it=format_bytes.cbegin();it!=format_bytes.cend();++it){
            if(chart->painted_area()<=0||std::abs(chart->tile_area(it.key())/chart->painted_area()-static_cast<double>(it.value())/static_cast<double>(total_bytes))>1e-7||
                !chart->accessibleDescription().contains(it.key()+": "+dashboard_charts_qt::files_label(format_files.value(it.key()))+" files"))return fail("Format ranking value or count oracle");
        }
    }else if(name=="05_directory_footprint"){
        directory_footprint::Tree tree;
        const auto record=report.value("root_footprint").toObject().value(root).toObject();
        if(!directory_footprint::parse(record,tree))return fail("Directory tree invalid");
        storage_profile::Count expected;for(const auto& input:inputs)if(input.path.startsWith("nested/"))expected.merge({1,input.size});
        bool found=false;
        for(const auto& node:tree.nodes)if(node.path=="nested"){
            storage_profile::Count actual;for(const auto& c:node.counts)if(!actual.merge(c))return fail("Directory count overflow");
            found=actual==expected;
        }
        if(!found)return fail("Nested directory oracle");
        if(!findChildren<QTabWidget*>().isEmpty()||findChildren<QComboBox*>().size()!=1||!findChild<QComboBox*>("homeCalendarYear"))return fail("Directory controls");
        const auto* panel=findChild<QWidget*>("storageDirectoryFootprint");
        bool found_root=false;
        if(panel)for(const auto* button:panel->findChildren<QPushButton*>())
            if(button->text()==QDir::toNativeSeparators(root))found_root=true;
        if(!found_root)return fail("Fixed root ranking missing");
    }else if(name=="06_media_age_heatmap"){
        storage_profile_qt::Profile profile;if(!storage_profile_qt::parse(report,profile))return fail("Age profile");
        for(std::size_t i=0;i<3;++i)for(std::size_t j=0;j<7;++j){
            if(profile.ages[i][j].files!=age_files[i][j]||profile.ages[i][j].bytes!=age_bytes[i][j])return fail("Age oracle mismatch");
        }
        auto* heat=findChild<QWidget*>("storageAgeHeatmap");
        if(!heat||!findChildren<QTabWidget*>().isEmpty())return fail("Age panel");
        home_inventory_qt::Inventory calendar;if(!home_inventory_qt::aggregate(report,calendar)||calendar.files!=static_cast<quint64>(inputs.size())||heat->accessibleDescription()=="Not indexed"||heat->grab().isNull())return fail("Age heatmap render");
    }else if(name=="21_media_density"){
        qint64 used=0;QSet<QString> seen;for(const auto& item:devices_){const auto v=item.toObject();const auto id=v.value("volume_id").toString();if(!id.isEmpty()&&!seen.contains(id)){seen.insert(id);used+=v.value("capacity").toInteger()-v.value("free").toInteger();}}
        if(used<=0)return fail("Density denominator unavailable");
        const auto expected=QString::number(100.0*static_cast<double>(total_bytes)/static_cast<double>(used),'f',1)+"%";
        const auto* chart=findChild<QWidget*>("storageDistributionChart");
        if(!chart||!chart->toolTip().contains("Media density · "+expected))return fail("Density display oracle");
    }
    // Capture actual visible application state before revoking this fixture's consent.
    if(!grab().save(evidence_dir.filePath(name+".png")))return fail("Screenshot capture");
    const auto payload=QJsonDocument(QJsonObject{{"case",name},{"operation","normal consent, restricted quick scan, real volume selection"},
        {"expected_files",static_cast<qint64>(inputs.size())},{"expected_logical_bytes",static_cast<qint64>(total_bytes)},
        {"actual_report",report},{"scope_isolated",true}}).toJson(QJsonDocument::Indented);
    QSaveFile evidence(evidence_dir.filePath(name+".json"));
    return evidence.open(QIODevice::WriteOnly)&&evidence.write(payload)==payload.size()&&evidence.commit();
#else
    Q_UNUSED(name);return false;
#endif
}
#endif
