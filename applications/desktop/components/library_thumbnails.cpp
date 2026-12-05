#include "library_thumbnails.hpp"
#include "icons.hpp"
#include <QCryptographicHash>
#include <array>
#include <QListView>
#include <QAbstractItemView>
#include <QDir>
#include "../views/library.hpp"
#include "../services/library_catalog_qt.hpp"
#include <QFileSystemModel>
#include <QAbstractProxyModel>
#include <QFileInfo>
#include <QDateTime>
#include <QPainter>
#include <QPainterPath>
#include <QApplication>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QTextOption>
#include <QTextLayout>
#include <QDebug>
#include <QMouseEvent>
#include <QEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QCoreApplication>
#include <QRegularExpression>
#include <utility>
#include <QThread>
#include <QScrollBar>
#include <algorithm>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
QModelIndex native_index(QModelIndex index){
    while(index.isValid()){
        const auto* proxy=qobject_cast<const QAbstractProxyModel*>(index.model());
        if(!proxy)break;
        index=proxy->mapToSource(index);
    }
    return index;
}
QFileInfo entry_info(const QModelIndex& index){
    const auto native=native_index(index);
    if(const auto* catalog=dynamic_cast<const LibraryCatalog*>(native.model()))return catalog->fileInfo(native);
    if(const auto* fs=qobject_cast<const QFileSystemModel*>(native.model()))return fs->fileInfo(native);
    return {};
}
QModelIndex lookup_source(const QAbstractItemModel* model,const QString& path){
    if(const auto* proxy=qobject_cast<const QAbstractProxyModel*>(model))return proxy->mapFromSource(lookup_source(proxy->sourceModel(),path));
    if(const auto* catalog=dynamic_cast<const LibraryCatalog*>(model))return catalog->pathIndex(path);
    if(const auto* fs=qobject_cast<const QFileSystemModel*>(model))return fs->index(path);
    return {};
}
}

LibraryThumbnails::LibraryThumbnails(QListView* view,QFileSystemModel* model)
    :QStyledItemDelegate(view),view_(view),visible_view_(view),model_(model){
    view_->viewport()->installEventFilter(this);
    hover_animation_.setDuration(130);
    hover_animation_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&hover_animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){
        hover_progress_=value.toReal();
        if(hover_.isValid())view_->viewport()->update(view_->visualRect(hover_));
        if(previous_hover_.isValid())view_->viewport()->update(view_->visualRect(previous_hover_));
    });
    dispatch_.setSingleShot(true);
    dispatch_.setInterval(5);
    clock_.start();
    retry_timer_.setInterval(1000);
    connect(&retry_timer_,&QTimer::timeout,this,[this]{
        bool expired=false;const auto now=clock_.elapsed();
        for(auto it=retry_after_.begin();it!=retry_after_.end();){
            if(it.value()<=now){it=retry_after_.erase(it);expired=true;}else ++it;
        }
        if(retry_after_.isEmpty())retry_timer_.stop();
        if(expired&&active_&&visible_view_)visible_view_->viewport()->update();
    });
    storage_deadline_.setSingleShot(true);storage_deadline_.setInterval(2500);
    connect(&storage_deadline_,&QTimer::timeout,this,[this]{storage_probe_.kill();});
    connect(&storage_probe_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
        storage_deadline_.stop();
        const auto raw=storage_probe_.readAllStandardOutput();
        if(code==0&&status==QProcess::NormalExit&&raw.size()<=65536){
            const auto report=QJsonDocument::fromJson(raw).object();
            const auto disks=report.value("disks").toArray();
            if(report.value("topology_complete").toBool()&&!disks.isEmpty()){
                int limit=6;
                for(const auto& disk:disks){
                    const auto medium=disk.toObject().value("medium").toString();
                    limit=std::min(limit,medium=="nvme"?6:medium=="solid_state"?4:medium=="rotating"?1:2);
                }
                storage_limit_=limit;
            }
        }
        if(active_)dispatch_.start();
    });
    connect(&storage_probe_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){if(error==QProcess::FailedToStart)storage_deadline_.stop();});
    connect(&dispatch_,&QTimer::timeout,this,[this]{pump();});
    prefetch_.setSingleShot(true);prefetch_.setInterval(80);
    connect(&prefetch_,&QTimer::timeout,this,[this]{
        if(!active_||!visible_view_||!visible_view_->isVisible())return;
        const auto rect=visible_view_->viewport()->rect();
        // Only a bounded band adjacent to the viewport, never the whole folder.
        int first=-1,last=-1;
        for(int y=4;y<rect.height();y+=32)for(int x=4;x<rect.width();x+=64){
            const auto index=visible_view_->indexAt(QPoint(x,y));
            if(index.isValid()){if(first<0||index.row()<first)first=index.row();last=qMax(last,index.row());}
        }
        if(first<0)return;
        const auto count=visible_view_->model()->rowCount(visible_view_->rootIndex());
        const auto begin=qMax(0,first-16),end=qMin(count,last+17);
        for(int row=begin;row<end;++row){
            if(row>=first&&row<=last)continue;
            const auto index=visible_view_->model()->index(row,0,visible_view_->rootIndex());
            if(index.isValid())static_cast<void>(visible_thumbnail(index));
        }
    });
    view_->setProperty("thumbnailScrollConnected",true);
    connect(view_->verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{prefetch_.start();dispatch_.start();});
}

LibraryThumbnails::~LibraryThumbnails(){
    active_=false;dispatch_.stop();prefetch_.stop();retry_timer_.stop();storage_deadline_.stop();
    QObject::disconnect(&storage_probe_,nullptr,this,nullptr);
    if(storage_probe_.state()!=QProcess::NotRunning){storage_probe_.kill();storage_probe_.waitForFinished(1000);}
    for(auto& lane:lanes_){
        lane->deadline.stop();QObject::disconnect(&lane->process,nullptr,this,nullptr);
        if(lane->process.state()!=QProcess::NotRunning)lane->process.kill();
    }
    for(auto& lane:lanes_)if(lane->process.state()!=QProcess::NotRunning)lane->process.waitForFinished(1000);
}

int LibraryThumbnails::parallelism()const{
    int count=std::clamp(QThread::idealThreadCount()/2,1,6);
#ifdef Q_OS_WIN
    MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
    if(GlobalMemoryStatusEx(&memory)){
        // Native fallback can require substantial private working memory.
        count=std::min(count,static_cast<int>(std::min<ULONGLONG>(6,memory.ullAvailPhys/(2ull*1024*1024*1024))));
    }
    // Avoid device queries on the GUI thread; the asynchronous native
    // topology probe owns storage detection. UNC paths stay conservative.
    if(visible_view_&&QDir::fromNativeSeparators(entry_info(visible_view_->rootIndex()).absoluteFilePath()).startsWith("//"))
        count=std::min(count,2);
#endif
    return std::clamp(std::min(count,storage_limit_),1,6);
}

void LibraryThumbnails::refresh_storage_profile(){
    if(!visible_view_)return;
    const auto root=entry_info(visible_view_->rootIndex()).absoluteFilePath();
    if(root.isEmpty()||root==storage_root_||storage_probe_.state()!=QProcess::NotRunning)return;
    storage_root_=root;storage_limit_=2;
    const auto cli=QDir(QCoreApplication::applicationDirPath()).filePath("media_cli.exe");
    if(!QFileInfo(cli).isFile())return;
    storage_probe_.setStandardErrorFile(QProcess::nullDevice());
    storage_deadline_.start();
    storage_probe_.start(cli,{"storage-probe",root});
}

void LibraryThumbnails::cancel(Lane& lane){
    if(lane.running.key.isEmpty()||lane.discard)return;
    lane.discard=true;
    // The helper enters a kill-on-close Job before processing any request.
    // Terminating it therefore also terminates its decoder descendants.
    if(lane.process.state()!=QProcess::NotRunning)lane.process.kill();
}

void LibraryThumbnails::create_lane(){
    auto lane=std::make_unique<Lane>();
    auto* slot=lane.get();
    slot->deadline.setSingleShot(true);slot->deadline.setInterval(26000);
    connect(&slot->deadline,&QTimer::timeout,this,[slot]{slot->failed=true;slot->process.kill();});
    connect(&slot->process,&QProcess::started,this,[slot]{
        if(!slot->request.isEmpty()&&slot->process.write(slot->request)!=slot->request.size()){
            slot->failed=true;slot->process.kill();
        }
        slot->request.clear();
    });
    connect(&slot->process,&QProcess::readyReadStandardOutput,this,[this,slot]{drain(*slot);});
    connect(&slot->process,&QProcess::readyReadStandardError,this,[slot]{
        const auto diagnostic=slot->process.readAllStandardError().left(512);
        if(!diagnostic.isEmpty())qWarning().noquote()<<"Library thumbnail:"<<QString::fromUtf8(diagnostic);
    });
    connect(&slot->process,&QProcess::errorOccurred,this,[this,slot](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)finish(*slot,{},false);
    });
    connect(&slot->process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this,slot](int,QProcess::ExitStatus){
        if(!slot->running.key.isEmpty())finish(*slot,{},false);
        slot->output.clear();slot->request.clear();slot->completed=0;
        if(active_)dispatch_.start();
    });
    lanes_.push_back(std::move(lane));
}

bool LibraryThumbnails::in_flight(const QString& source)const{
    for(const auto& lane:lanes_)if(lane->running.path==source&&!lane->running.key.isEmpty()&&!lane->discard)return true;
    return false;
}

void LibraryThumbnails::clear_requests(bool discard){
    dispatch_.stop();prefetch_.stop();queue_.clear();pending_.clear();
    for(auto& lane:lanes_)if(!lane->running.key.isEmpty()){
        if(discard)cancel(*lane);
        pending_.insert(lane->running.key);
    }
}

void LibraryThumbnails::set_hover(const QModelIndex& index){
    if(hover_==index)return;
    hover_animation_.stop();
    if(previous_hover_.isValid())view_->viewport()->update(view_->visualRect(previous_hover_));
    previous_hover_=hover_;
    hover_=index;
    hover_progress_=0.0;
    hover_animation_.setStartValue(0.0);hover_animation_.setEndValue(1.0);hover_animation_.start();
}

bool LibraryThumbnails::eventFilter(QObject* watched,QEvent* event){
    if(watched==view_->viewport()){
        if(event->type()==QEvent::MouseMove)set_hover(view_->indexAt(static_cast<QMouseEvent*>(event)->position().toPoint()));
        else if(event->type()==QEvent::Leave){set_hover(QModelIndex());if(pressed_.isValid())view_->viewport()->update(view_->visualRect(pressed_));pressed_=QModelIndex();}
        else if(event->type()==QEvent::MouseButtonPress&&static_cast<QMouseEvent*>(event)->button()==Qt::LeftButton){
            pressed_=view_->indexAt(static_cast<QMouseEvent*>(event)->position().toPoint());
            if(pressed_.isValid())view_->viewport()->update(view_->visualRect(pressed_));
        }else if(event->type()==QEvent::MouseButtonRelease){
            if(pressed_.isValid())view_->viewport()->update(view_->visualRect(pressed_));
            pressed_=QModelIndex();
        }
    }
    return QObject::eventFilter(watched,event);
}

void LibraryThumbnails::configure(Command command,Allow allow){
    command_=std::move(command);allow_=std::move(allow);cache_.clear();retry_after_.clear();reset();
}
void LibraryThumbnails::reset(){
    clear_requests(true);
    if(visible_view_)visible_view_->viewport()->update();
}
void LibraryThumbnails::set_active(bool active){
    active_=active;
    if(!active)clear_requests(true);
    else if(visible_view_){visible_view_->viewport()->update();prefetch_.start();}
}
void LibraryThumbnails::set_visible_view(QAbstractItemView* view){
    if(!view||view==visible_view_)return;
    visible_view_=view;clear_requests(false);
    if(!view->property("thumbnailScrollConnected").toBool()){
        view->setProperty("thumbnailScrollConnected",true);
        connect(view->verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{prefetch_.start();dispatch_.start();});
    }
    visible_view_->viewport()->update();prefetch_.start();
}

QString LibraryThumbnails::identity(const QString& path){
    return cached_identity(QFileInfo(path));
}

QString LibraryThumbnails::cached_identity(const QFileInfo& info){
    if(!info.isFile()||info.isSymLink())return {};
    const auto absolute=QDir::cleanPath(info.absoluteFilePath());
    if(absolute.isEmpty())return {};
    return absolute+'\n'+QString::number(info.size())+'\n'+QString::number(info.lastModified().toMSecsSinceEpoch())+'\n'+QString::number(info.birthTime().toMSecsSinceEpoch());
}

QPixmap LibraryThumbnails::thumbnail(const QString& source)const{
    const auto* value=cache_.object(identity(source));return value?*value:QPixmap();
}
void LibraryThumbnails::remember(const QString& source,const QPixmap& pixmap){
    const auto key=identity(source);
    if(key.isEmpty()||pixmap.isNull())return;
    cache_.insert(key,new QPixmap(pixmap),qMax(1,pixmap.width()*pixmap.height()*4+512));
    repaint_file(source);
}

void LibraryThumbnails::repaint_file(const QString& source){
    if(!visible_view_||!visible_view_->isVisible())return;
    const auto index=lookup_source(visible_view_->model(),source);
    if(index.isValid()&&index.parent()==visible_view_->rootIndex())visible_view_->viewport()->update(visible_view_->visualRect(index));
}

QIcon LibraryThumbnails::audio_cover(const QFileInfo& info){
    static const auto patterns=LibraryView::patterns(LibraryView::Mode::Audio);
    if(!info.isFile()||!patterns.contains("*."+info.suffix().toLower()))return {};
    // Stable pseudo-random pastel per file, not per repaint or extension.
    // Pre-render the small palette once, keeping paint and scroll work bounded.
    static const auto palette=[]{
        constexpr std::array<const char*,12> colors{
            "#F3E4E5","#E5EBF5","#E4EEE7","#F3EBD9",
            "#ECE5F4","#F4E6DC","#E0EEEE","#F0E3EC",
            "#E8EBD9","#E7E9EF","#DDEBEF","#F2E5DA"
        };
        std::array<QIcon,colors.size()> result{};
        for(std::size_t i=0;i<colors.size();++i)
            result[i]=desktop_icon(DesktopGlyph::AudioCover,QColor("#771719"),QColor(colors[i]));
        return result;
    }();
    const auto identity=QDir::cleanPath(info.absoluteFilePath()).toCaseFolded();
    const auto digest=QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256);
    const auto value=(static_cast<unsigned>(static_cast<unsigned char>(digest[0]))<<8)|
        static_cast<unsigned>(static_cast<unsigned char>(digest[1]));
    return palette[value%palette.size()];
}

QPixmap LibraryThumbnails::visible_thumbnail(const QModelIndex& index)const{
    if(!active_||!command_||!allow_||index.column()!=0||!index.isValid())return {};
    // QFileSystemModel already owns this metadata. Do not resolve filesystem
    // paths or query external drives for every paint / mouse-wheel event.
    const auto info=entry_info(index);
    static const auto patterns=LibraryView::patterns(LibraryView::Mode::Images)+LibraryView::patterns(LibraryView::Mode::Videos)+LibraryView::patterns(LibraryView::Mode::Audio);
    if(!patterns.contains("*."+info.suffix().toLower()))return {};
    const auto key=cached_identity(info);
    if(key.isEmpty())return {};
    if(const auto* cached=cache_.object(key))return *cached;
    const_cast<LibraryThumbnails*>(this)->enqueue(info.absoluteFilePath(),key);
    return {};
}

bool LibraryThumbnails::has_thumbnail(const QString& source)const{
    const auto* value=cache_.object(identity(source));
    return value&&!value->isNull();
}

QImage LibraryThumbnails::parse_preview(const QByteArray& bytes){
    if(bytes.size()>1024*1024)return {};
    QJsonParseError error{};
    const auto document=QJsonDocument::fromJson(bytes,&error);
    if(error.error!=QJsonParseError::NoError||!document.isObject())return {};
    const auto result=document.object();
    const int w=result.value("width").toInt(),h=result.value("height").toInt();
    const auto hex=result.value("rgb_hex").toString().toLatin1();
    const auto digest=result.value("source_sha256").toString();
    static const QRegularExpression digest_pattern("^[0-9a-f]{64}$");
    static const QRegularExpression rgb_pattern("^[0-9a-fA-F]+$");
    if(w<=0||h<=0||w>192||h>192||hex.size()!=w*h*6||
        (result.value("encoding").toString()!="shell_rgb8"&&!digest_pattern.match(digest).hasMatch())||
        !rgb_pattern.match(QString::fromLatin1(hex)).hasMatch())return {};
    const auto rgb=QByteArray::fromHex(hex);
    if(rgb.size()!=w*h*3)return {};
    return QImage(reinterpret_cast<const uchar*>(rgb.constData()),w,h,w*3,QImage::Format_RGB888).copy();
}

QSize LibraryThumbnails::sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index)const{
    if(view_->viewMode()==QListView::IconMode&&view_->gridSize().isValid())return view_->gridSize()-QSize(4,4);
    return QStyledItemDelegate::sizeHint(option,index);
}

void LibraryThumbnails::paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index) const{
    if(view_->viewMode()!=QListView::IconMode){QStyledItemDelegate::paint(painter,option,index);return;}
    QStyleOptionViewItem item(option);
    initStyleOption(&item,index);
    const auto cached=visible_thumbnail(index);
    const auto cover=audio_cover(entry_info(index));
    const bool audio=!cover.isNull();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    const bool selected=item.state.testFlag(QStyle::State_Selected);
    const bool down=pressed_==index;
    const qreal hover=hover_==index?hover_progress_:previous_hover_==index?1.0-hover_progress_:0.0;
    const auto face=QRectF(item.rect).adjusted(2,2,-2,-2).translated(0,down?1.0:-hover);
    if(selected||hover>0.0||down){
        QColor shadow("#503333");shadow.setAlpha(qRound(14*hover));
        if(!down){painter->setPen(Qt::NoPen);painter->setBrush(shadow);painter->drawRoundedRect(face.translated(0,2),8,8);}
        QColor fill(down?"#ead8d8":selected?"#f2e6e6":"#faf4f4");
        QColor outline(selected||down?"#c79d9d":"#e9dada");
        if(!selected&&!down){fill.setAlpha(qRound(255*hover));outline.setAlpha(qRound(255*hover));}
        painter->setPen(QPen(outline,1));painter->setBrush(fill);
        painter->drawRoundedRect(face,8,8);
    }
    const auto extent=view_->iconSize();
    const int side=qMax(1,qMin(audio?qMin(82,extent.width()):extent.width(),qRound(face.width())-18));
    const QRect picture(qRound(face.center().x()-side/2.0),qRound(face.top()+9),side,side);
    // Draw real pixels at the actual target size (QIcon can refuse to upscale).
    if(!cached.isNull()){
        const auto scaled=cached.scaled(picture.size(),Qt::KeepAspectRatio,Qt::SmoothTransformation);
        if(audio){
            painter->save();
            QPainterPath shape;shape.addRoundedRect(QRectF(picture),7,7);
            painter->setClipPath(shape,Qt::IntersectClip);
            painter->fillRect(picture,QColor("#f6f1f1"));
        }
        painter->drawPixmap(QRect(QPoint(picture.center().x()-scaled.width()/2,picture.center().y()-scaled.height()/2),scaled.size()),scaled);
        if(audio)painter->restore();
    }else if(audio){
        cover.paint(painter,picture,Qt::AlignCenter);
    }else{
        const auto fallback=item.icon.pixmap(QSize(48,48));
        if(!fallback.isNull()){
            const auto scaled=fallback.scaled(qMin(48,picture.width()),qMin(48,picture.height()),Qt::KeepAspectRatio,Qt::SmoothTransformation);
            painter->drawPixmap(QRect(QPoint(picture.center().x()-scaled.width()/2,picture.center().y()-scaled.height()/2),scaled.size()),scaled);
        }
    }
    painter->setFont(item.font);
    painter->setPen(QColor("#393333"));
    const QRectF text_area(face.left()+8,picture.bottom()+(audio?4:7),face.width()-16,face.bottom()-picture.bottom()-(audio?6:9));
    const QFontMetrics metrics(item.font);
    QTextOption text_options(Qt::AlignHCenter|Qt::AlignTop);
    text_options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    QTextLayout lines(item.text,item.font);
    lines.setTextOption(text_options);
    lines.beginLayout();
    auto first=lines.createLine();
    if(first.isValid()){
        first.setLineWidth(text_area.width());
        first.setPosition(QPointF(0,0));
    }
    lines.endLayout();
    painter->setClipRect(text_area);
    if(first.isValid()){
        const int consumed=first.textLength();
        if(consumed>=item.text.size())painter->drawText(text_area,Qt::AlignHCenter|Qt::AlignTop,item.text);
        else{
            painter->drawText(QRectF(text_area.left(),text_area.top(),text_area.width(),metrics.height()),Qt::AlignHCenter|Qt::AlignVCenter,item.text.left(consumed));
            painter->drawText(QRectF(text_area.left(),text_area.top()+metrics.height(),text_area.width(),metrics.height()),Qt::AlignHCenter|Qt::AlignVCenter,metrics.elidedText(item.text.mid(consumed),Qt::ElideMiddle,qRound(text_area.width())));
        }
    }
    painter->restore();
}

bool LibraryThumbnails::visible(const Request& request,bool margin)const{
    if(!visible_view_||!visible_view_->isVisible())return false;
    const auto index=lookup_source(visible_view_->model(),request.path);
    if(!index.isValid()||index.parent()!=visible_view_->rootIndex())return false;
    auto rect=visible_view_->viewport()->rect();
    if(margin)rect.adjust(0,-rect.height(),0,rect.height());
    return visible_view_->visualRect(index).intersects(rect);
}
void LibraryThumbnails::enqueue(const QString& path,const QString& key){
    if(!active_||path==priority_source_||pending_.contains(key)||retry_after_.value(key,0)>clock_.elapsed())return;
    if(queue_.size()>=192){
        // Drop offscreen requests before declining a new visible item.
        for(auto it=queue_.begin();it!=queue_.end();){
            if(!visible(*it,true)){pending_.remove(it->key);it=queue_.erase(it);}else ++it;
        }
        if(queue_.size()>=192)return;
    }
    pending_.insert(key);queue_.enqueue({path,key});
    if(!dispatch_.isActive())dispatch_.start();
}
void LibraryThumbnails::pump(){
    if(!active_||!visible_view_||!visible_view_->isVisible()){clear_requests(true);return;}
    refresh_storage_profile();
    const auto limit=parallelism();
    for(auto& slot:lanes_)if(!slot->running.key.isEmpty()&&!visible(slot->running,true))cancel(*slot);
    if(queue_.isEmpty())return;
    while(static_cast<int>(lanes_.size())<limit)create_lane();
    int busy=0;
    for(const auto& slot:lanes_)if(!slot->running.key.isEmpty())++busy;
    for(auto& slot:lanes_){
        if(busy>=limit||queue_.isEmpty())break;
        if(!slot->running.key.isEmpty()||slot->process.state()==QProcess::Starting||slot->completed>=64)continue;
        // Prioritize visible files over speculative prefetch.
        auto next=std::find_if(queue_.begin(),queue_.end(),[this](const Request& r){return visible(r);});
        if(next==queue_.end())next=queue_.begin();
        while(next!=queue_.end()){
            const auto request=*next;queue_.erase(next);
            if(request.path!=priority_source_&&!cache_.contains(request.key)&&allow_&&allow_(request.path)&&
                identity(request.path)==request.key&&visible(request,true)){
                const auto args=command_(request.path);
                if(args.size()==5&&args[1]=="--library-thumbnail"){
                    slot->running=request;slot->failed=false;slot->discard=false;slot->output.clear();
                    slot->request=QJsonDocument(QJsonObject{{"source",args[2]},{"kind",args[3]},{"bin",args[4]}}).toJson(QJsonDocument::Compact)+'\n';
                    slot->deadline.start();++busy;
                    if(slot->process.state()==QProcess::NotRunning){
                        slot->process.setProgram(args.first());slot->process.setArguments({"--library-thumbnail-server"});slot->process.start();
                    }else{
                        if(slot->process.write(slot->request)!=slot->request.size()){slot->failed=true;slot->process.kill();}
                        slot->request.clear();
                    }
                    break;
                }
            }
            pending_.remove(request.key);
            next=std::find_if(queue_.begin(),queue_.end(),[this](const Request& r){return visible(r);});
            if(next==queue_.end())next=queue_.begin();
        }
    }
}
void LibraryThumbnails::drain(Lane& lane){
    const auto bytes=lane.process.readAllStandardOutput();
    if(lane.running.key.isEmpty()||lane.output.size()+bytes.size()>1024*1024){
        lane.failed=true;lane.process.kill();return;
    }
    lane.output+=bytes;
    const auto newline=lane.output.indexOf('\n');
    if(newline<0)return;
    if(newline!=lane.output.size()-1){lane.failed=true;lane.process.kill();return;}
    const auto response=lane.output.left(newline);
    finish(lane,response,!lane.failed);
}
void LibraryThumbnails::finish(Lane& lane,const QByteArray& response,bool success){
    if(lane.running.key.isEmpty())return;
    lane.deadline.stop();
    const auto completed=lane.running;
    if(!lane.discard&&allow_&&allow_(completed.path)&&identity(completed.path)==completed.key&&!has_thumbnail(completed.path)){
        const auto image=success?parse_preview(response):QImage();
        if(!image.isNull())remember(completed.path,QPixmap::fromImage(image));
        else{
            if(retry_after_.size()>=4096)retry_after_.clear();
            const bool audio=!audio_cover(QFileInfo(completed.path)).isNull();
            retry_after_.insert(completed.key,clock_.elapsed()+(audio?300000:30000));
            if(!retry_timer_.isActive())retry_timer_.start();
        }
    }
    pending_.remove(completed.key);lane.running={};lane.output.clear();lane.request.clear();
    // Recycle helpers periodically. The decoder sandbox is still per file.
    if(++lane.completed>=64&&lane.process.state()==QProcess::Running)lane.process.closeWriteChannel();
    if(active_){
        repaint_file(completed.path);
        if(queue_.isEmpty()&&visible_view_&&visible_view_->isVisible())visible_view_->viewport()->update();
        dispatch_.start();
    }
}

LibraryDetailsRows::LibraryDetailsRows(QAbstractItemView* view,LibraryThumbnails* thumbnails)
    :QStyledItemDelegate(view),thumbnails_(thumbnails){}

QSize LibraryDetailsRows::sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index)const{
    auto size=QStyledItemDelegate::sizeHint(option,index);
    size.setHeight(qMax(size.height(),38));return size;
}

void LibraryDetailsRows::paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const{
    if(index.column()!=0){QStyledItemDelegate::paint(painter,option,index);return;}
    QStyleOptionViewItem item(option);initStyleOption(&item,index);
    const auto preview=thumbnails_->visible_thumbnail(index);
    if(!preview.isNull())item.icon=QIcon(preview.scaled(32,32,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    else{
        const auto cover=LibraryThumbnails::audio_cover(entry_info(index));
        if(!cover.isNull())item.icon=cover;
    }
    if(preview.isNull()&&!item.icon.isNull()){
        const auto icon=item.icon.pixmap(QSize(32,32));
        if(!icon.isNull())item.icon=QIcon(icon.scaled(32,32,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    }
    item.decorationSize=QSize(32,32);
    item.decorationPosition=QStyleOptionViewItem::Left;
    const auto* style=item.widget?item.widget->style():QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem,&item,painter,item.widget);
}
