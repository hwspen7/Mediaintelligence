#include "../../../interfaces/storage_engine/media_formats.hpp"
#include "library.hpp"
#include "../services/library_catalog_qt.hpp"
#include "../components/ribbon_button.hpp"
#include "../components/library_thumbnails.hpp"
#include "../components/icons.hpp"
#include <QAbstractProxyModel>
#include <QSortFilterProxyModel>
#include <QShortcut>
#include <QClipboard>
#include <QKeySequence>
#include <QtWidgets>
#include <QFileSystemModel>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QStyleOption>
#include <utility>

namespace {
// Hide directory rows at the current scope without removing the internal
// ancestor chain required by QFileSystemModel and persistent root indexes.
class LibraryMediaProxy final:public QSortFilterProxyModel{
    QString directory_;
    LibraryView::Mode mode_=LibraryView::Mode::All;
    QString extension_;
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    void set_scope(const QString& directory,LibraryView::Mode mode,const QString& extension){
        if(directory_==directory&&mode_==mode&&extension_==extension)return;
        directory_=directory;mode_=mode;extension_=extension;invalidate();
    }
protected:
    bool filterAcceptsRow(int row,const QModelIndex& parent)const override{
        const auto* fs=qobject_cast<const QFileSystemModel*>(sourceModel());
        if(!fs||directory_.isEmpty()||!parent.isValid())return true;
        const auto parentPath=QDir::cleanPath(QDir::fromNativeSeparators(fs->filePath(parent)));
#ifdef Q_OS_WIN
        constexpr auto comparison=Qt::CaseInsensitive;
#else
        constexpr auto comparison=Qt::CaseSensitive;
#endif
        if(parentPath.compare(QDir::cleanPath(QDir::fromNativeSeparators(directory_)),comparison)!=0)return true;
        const auto entry=fs->index(row,0,parent);
        if(!entry.isValid())return false;
        const auto info=fs->fileInfo(entry);
        if(info.isSymLink())return false;
        if(mode_==LibraryView::Mode::Folders){
#ifdef Q_OS_WIN
            if(info.isJunction())return false;
#endif
            return info.isDir();
        }
        return info.isFile()&&LibraryView::matches_media(info.fileName(),mode_,extension_);
    }
};
class CatalogProxy final:public QSortFilterProxyModel{
    LibraryView::Mode mode_=LibraryView::Mode::All;
    QString disk_,extension_;
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    void scope(LibraryView::Mode mode,const QString& disk,const QString& extension){
        if(mode_==mode&&disk_==disk&&extension_==extension)return;
        mode_=mode;disk_=disk;extension_=extension;invalidate();
    }
protected:
    bool filterAcceptsRow(int row,const QModelIndex& parent)const override{
        const auto* catalog=static_cast<const LibraryCatalog*>(sourceModel());
        const auto f=catalog->fileInfo(catalog->index(row,0,parent));
        const auto path=QDir::fromNativeSeparators(f.absoluteFilePath());
        const auto prefix=disk_.endsWith('/')?disk_:disk_+'/';
#ifdef Q_OS_WIN
        constexpr auto comparison=Qt::CaseInsensitive;
#else
        constexpr auto comparison=Qt::CaseSensitive;
#endif
        return (disk_.isEmpty()||path.startsWith(prefix,comparison))&&LibraryView::matches_media(f.fileName(),mode_,extension_);
    }
};
class LibraryPathLabel final:public QLabel{
public:
    using QLabel::QLabel;
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setFont(font());
        painter.setPen(QColor("#514849"));
        painter.drawText(contentsRect(),Qt::AlignLeft|Qt::AlignVCenter,fontMetrics().elidedText(text(),Qt::ElideMiddle,contentsRect().width()));
    }
};
}

QStringList LibraryView::patterns(Mode mode){
    QStringList result;
    for(const auto& entry:media::media_formats){
        if(mode==Mode::Images&&entry.family!=media::FormatFamily::image)continue;
        if(mode==Mode::Videos&&entry.family!=media::FormatFamily::video)continue;
        if(mode==Mode::Audio&&entry.family!=media::FormatFamily::audio)continue;
        result<<QString("*")+QString::fromUtf8(reinterpret_cast<const char*>(entry.extension.data()),static_cast<qsizetype>(entry.extension.size()));
    }
    return result;
}

bool LibraryView::matches_media(const QString& filename,Mode mode,const QString& extension){
    // Classify the last suffix only, using the same registry as native discovery.
    // This is a discovery rule, not evidence of decodability or file content.
    static const auto families=[]{
        QHash<QString,media::FormatFamily> result;
        for(const auto& entry:media::media_formats){
            const auto suffix=QString::fromUtf8(reinterpret_cast<const char*>(entry.extension.data()),static_cast<qsizetype>(entry.extension.size()));
            result.insert(suffix,entry.family);
        }
        return result;
    }();
    if(mode==Mode::Folders)return false;
    const auto dot=filename.lastIndexOf('.');
    if(dot<=0||dot+1==filename.size())return false;
    const auto suffix=filename.mid(dot).toLower();
    const auto it=families.constFind(suffix);
    if(it==families.cend())return false;
    switch(mode){
        case Mode::Images:return it.value()==media::FormatFamily::image;
        case Mode::Videos:return it.value()==media::FormatFamily::video;
        case Mode::Audio:return it.value()==media::FormatFamily::audio;
        case Mode::FileTypes:return extension.isEmpty()||QString("*"+suffix).compare(extension,Qt::CaseInsensitive)==0;
        case Mode::All:case Mode::Indexed:return true;
        case Mode::Folders:return false;
    }
    return false;
}

bool LibraryView::within_root(const QString& root,const QString& candidate){
    if(root.isEmpty()||candidate.isEmpty())return false;
    const auto base=QDir::fromNativeSeparators(QFileInfo(root).canonicalFilePath());
    const auto resolved=QDir::fromNativeSeparators(QFileInfo(candidate).canonicalFilePath());
    if(base.isEmpty()||resolved.isEmpty())return false;
#ifdef Q_OS_WIN
    constexpr auto comparison=Qt::CaseInsensitive;
#else
    constexpr auto comparison=Qt::CaseSensitive;
#endif
    return resolved.compare(base,comparison)==0||
        resolved.startsWith(base.endsWith('/')?base:base+'/',comparison);
}

LibraryView::LibraryView(QWidget* parent):QWidget(parent){
    setObjectName("libraryBrowser");
    auto* layout=new QVBoxLayout(this);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(0);
    type_bar_=new QWidget;
    auto* bar=new QHBoxLayout(type_bar_);
    bar->setContentsMargins(0,0,0,6);
    bar->addStretch();
    types_=new QComboBox;
    types_->setObjectName("libraryFileTypes");
    types_->addItem("All media types");
    auto extensions=patterns(Mode::All);
    extensions.sort(Qt::CaseInsensitive);
    for(const auto& pattern:extensions)types_->addItem(pattern.mid(2).toUpper(),pattern);
    types_->hide();
    bar->addWidget(types_);
    layout->addWidget(type_bar_);
    type_bar_->hide();
    content_=new QStackedWidget;
    auto* empty=new QLabel("No media locations available.");
    empty->setAlignment(Qt::AlignCenter);
    content_->addWidget(empty);
    model_=new QFileSystemModel(this);
    model_->setReadOnly(true);
    model_->setOption(QFileSystemModel::DontUseCustomDirectoryIcons,true);
    model_->setResolveSymlinks(false);
    model_->setNameFilterDisables(false);
    proxy_=new LibraryMediaProxy(this);proxy_->setSourceModel(model_);
    catalog_=new LibraryCatalog(this);catalog_proxy_=new CatalogProxy(this);catalog_proxy_->setSourceModel(catalog_);catalog_proxy_->setSortRole(LibraryCatalog::sortRole);catalog_proxy_->setSortCaseSensitivity(Qt::CaseInsensitive);
    tree_=new QTreeView;
    tree_->setObjectName("libraryFiles");
    tree_->setModel(proxy_);
    tree_->setRootIsDecorated(false);
    tree_->setItemsExpandable(false);
    tree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree_->setDragEnabled(false);
    tree_->setAcceptDrops(false);
    tree_->setMouseTracking(true);
    tree_->setUniformRowHeights(true);
    tree_->setIconSize(QSize(32,32));
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setMinimumSectionSize(54);
    tree_->header()->setSectionResizeMode(0,QHeaderView::Stretch);
    tree_->setAlternatingRowColors(true);
    for(int column=1;column<4;++column)tree_->header()->setSectionResizeMode(column,QHeaderView::Interactive);
    tree_->header()->resizeSection(1,88);
    tree_->header()->resizeSection(2,94);
    tree_->header()->resizeSection(3,148);
    auto* browser=new QWidget;
    auto* browser_layout=new QHBoxLayout(browser);
    browser_layout->setContentsMargins(0,0,0,0);
    browser_layout->setSpacing(3);
    auto* views=new QStackedWidget;
    views->setObjectName("libraryArrangements");
    views->addWidget(tree_);
    items_=new QListView;
    items_->setObjectName("libraryItems");
    items_->setModel(proxy_);
    items_->setModelColumn(0);
    items_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    items_->setDragEnabled(false);
    items_->setAcceptDrops(false);
    items_->setMouseTracking(true);
    items_->setResizeMode(QListView::Adjust);
    items_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    items_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    items_->setSpacing(0);
    items_->setLayoutMode(QListView::Batched);
    items_->setBatchSize(128);
    items_->setWordWrap(true);
    items_->setUniformItemSizes(true);
    thumbnails_=new LibraryThumbnails(items_,model_);
    items_->setItemDelegate(thumbnails_);
    tree_->setItemDelegate(new LibraryDetailsRows(tree_,thumbnails_));
    views->addWidget(items_);
    selection_=tree_->selectionModel();
    items_->setSelectionModel(selection_);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
    items_->setSelectionMode(QAbstractItemView::SingleSelection);
    for(auto* viewport:{tree_->viewport(),items_->viewport()})viewport->installEventFilter(this);
    tree_->installEventFilter(this);
    items_->installEventFilter(this);
    browser_layout->addWidget(views,1);
    details_=new LibraryDetails(browser);
    browser_layout->addWidget(details_);
    details_->installEventFilter(this);
    content_->addWidget(browser);
    footer_=new QWidget(this);
    footer_->setObjectName("libraryToolbar");footer_->setFixedWidth(184);
    auto* footer_layout=new QVBoxLayout(footer_);
    footer_layout->setContentsMargins(0,1,0,1);
    footer_layout->setSpacing(1);
    auto* controls=new QHBoxLayout;
    controls->setContentsMargins(0,0,0,0);
    controls->setSpacing(2);
    const auto control=[](const QString& label,const QString& key,DesktopGlyph glyph){
        auto* button=new RibbonButton;
        button->set_compact();
        button->setText(label);
        button->setObjectName(key);
        button->setAccessibleName(label);
        button->setIcon(desktop_icon(glyph,QColor("#771719")));
        button->setPopupMode(QToolButton::InstantPopup);
        return button;
    };
    sort_=control("Sort","librarySort",DesktopGlyph::Sort);
    arrangement_=control("View","libraryArrangement",DesktopGlyph::View);
    arrangement_->setPopupMode(QToolButton::DelayedPopup);
    controls->addWidget(sort_);
    controls->addWidget(arrangement_);
    auto* pathRow=new QHBoxLayout;pathRow->setContentsMargins(4,0,4,0);pathRow->setSpacing(5);
    auto* path_title=new QLabel("Path");
    path_title->setObjectName("libraryFooterCaption");
    pathRow->addWidget(path_title);
    location_=new LibraryPathLabel("No library selected");
    location_->setObjectName("libraryCurrentPath");
    location_->setTextFormat(Qt::PlainText);
    location_->setWordWrap(false);
    location_->setFixedHeight(20);
    location_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    location_->setAccessibleName("Current path");
    location_->setContextMenuPolicy(Qt::CustomContextMenu);
    pathRow->addWidget(location_,1);footer_layout->addLayout(pathRow);footer_layout->addLayout(controls);
    items_->setViewMode(QListView::IconMode);
    items_->setFlow(QListView::LeftToRight);
    items_->setWrapping(true);
    items_->setMovement(QListView::Static);
    const auto apply_view=[this,views]{
        views->setCurrentIndex(thumbnail_view_?1:0);
        arrangement_->setToolTip(thumbnail_view_?"Switch to Details":"Switch to thumbnails");
        arrangement_->setAccessibleDescription(arrangement_->toolTip());
        thumbnails_->set_visible_view(thumbnail_view_?static_cast<QAbstractItemView*>(items_):static_cast<QAbstractItemView*>(tree_));
        thumbnails_->set_active(mode_!=Mode::Indexed&&(automatic_||!root_.isEmpty()));
        if(thumbnail_view_)update_grid();
        if(selection_->currentIndex().isValid()){
            if(thumbnail_view_)items_->scrollTo(selection_->currentIndex().siblingAtColumn(0));
            else tree_->scrollTo(selection_->currentIndex().siblingAtColumn(0));
        }
    };
    connect(arrangement_,&QToolButton::clicked,this,[this,apply_view]{thumbnail_view_=!thumbnail_view_;apply_view();});
    auto* sort_menu=new QMenu(sort_);
    sort_->setMenu(sort_menu);
    auto* columns=new QActionGroup(sort_menu);
    auto* directions=new QActionGroup(sort_menu);
    columns->setExclusive(true);directions->setExclusive(true);
    const auto apply_sort=[this,columns,directions]{
        auto* column=columns->checkedAction();auto* direction=directions->checkedAction();
        if(column&&direction){sort_column_=column->data().toInt();sort_order_=direction->data().toBool()?Qt::DescendingOrder:Qt::AscendingOrder;if(automatic_)catalog_proxy_->sort(sort_column_,sort_order_);else model_->sort(sort_column_,sort_order_);}
    };
    const QStringList sort_names{"Name","Type","Size","Date modified"};
    const QList<int> sort_columns{0,2,1,3};
    for(int index=0;index<sort_names.size();++index){
        auto* entry=sort_menu->addAction(sort_names[index]);
        entry->setCheckable(true);entry->setData(sort_columns[index]);columns->addAction(entry);
        entry->setChecked(index==0);
        connect(entry,&QAction::triggered,this,apply_sort);
    }
    sort_menu->addSeparator();
    for(int index=0;index<2;++index){
        auto* entry=sort_menu->addAction(index==0?"Ascending":"Descending");
        entry->setCheckable(true);entry->setData(index==1);directions->addAction(entry);
        entry->setChecked(index==0);
        connect(entry,&QAction::triggered,this,apply_sort);
    }
    apply_view();
    connect(selection_,&QItemSelectionModel::selectionChanged,this,[this]{update_selection();});
    connect(model_,&QFileSystemModel::directoryLoaded,this,[this](const QString&){focus_pending_file();});
    connect(proxy_,&QAbstractItemModel::rowsInserted,this,[this]{focus_pending_file();});
    connect(details_->findChild<QPushButton*>("libraryDetailsClose"),&QPushButton::clicked,this,[this]{clear_selection();});
    auto* index_panel=new QWidget;
    auto* index_layout=new QVBoxLayout(index_panel);
    index_layout->setContentsMargins(16,16,16,16);
    index_location_=new QLabel("No completed index");
    index_location_->setObjectName("libraryIndexedLocation");
    index_location_->setTextFormat(Qt::PlainText);
    index_location_->setWordWrap(true);
    index_count_=new QLabel;
    index_count_->setObjectName("libraryIndexedCount");
    index_count_->setTextFormat(Qt::PlainText);
    index_layout->addWidget(index_location_);
    index_layout->addWidget(index_count_);
    index_layout->addStretch();
    content_->addWidget(index_panel);
    layout->addWidget(content_,1);
    const auto parent_folder=[this]{
        if(automatic_||current_.isEmpty()||current_==root_||mode_==Mode::Indexed)return;
        QDir directory(current_);
        if(directory.cdUp())navigate(directory.absolutePath());
    };
    auto* parent_shortcut=new QShortcut(QKeySequence("Alt+Up"),this);
    parent_shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(parent_shortcut,&QShortcut::activated,this,parent_folder);
    location_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(location_,&QLabel::customContextMenuRequested,this,[this,parent_folder](const QPoint& point){
        QMenu menu;
        auto* copy=menu.addAction("Copy path");copy->setEnabled(!current_.isEmpty());
        connect(copy,&QAction::triggered,this,[this]{QApplication::clipboard()->setText(QDir::toNativeSeparators(current_));});
        auto* parent=menu.addAction("Parent folder");parent->setEnabled(!current_.isEmpty()&&current_!=root_&&mode_!=Mode::Indexed);
        connect(parent,&QAction::triggered,this,parent_folder);
        menu.exec(location_->mapToGlobal(point));
    });
    const auto enter=[this](const QModelIndex& entry){if(automatic_)return;const auto source=proxy_->mapToSource(entry);if(source.isValid()&&model_->isDir(source))navigate(model_->filePath(source));};
    connect(tree_,&QTreeView::doubleClicked,this,enter);
    connect(items_,&QListView::doubleClicked,this,enter);
    connect(types_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int){apply_filters();});
    model_->sort(0,Qt::AscendingOrder);
    discovery_status_=new QTimer(this);discovery_status_->setInterval(250);
    connect(discovery_status_,&QTimer::timeout,this,[this]{if(!automatic_){discovery_status_->stop();return;}const auto scope=disk_scope_.isEmpty()?QString("All disks"):QDir::toNativeSeparators(disk_scope_);location_->setText(scope+(catalog_->running()?" · Scanning":catalog_->limited()?" · Limit reached":QString()));location_->setToolTip(QString("%1 media candidates found%2").arg(catalog_->rowCount()).arg(catalog_->limited()?" (scan limit reached)":QString()));if(!catalog_->running())discovery_status_->stop();});
    select_mode(Mode::All);
}

void LibraryView::use_model(QAbstractItemModel* model){
    if(tree_->model()==model)return;
    clear_selection();
    QPointer<QItemSelectionModel> previous=selection_;
    disconnect(selection_,nullptr,this,nullptr);
    tree_->setModel(model);items_->setModel(model);
    selection_=tree_->selectionModel();auto* unused=items_->selectionModel();items_->setSelectionModel(selection_);
    if(unused&&unused!=selection_)unused->deleteLater();
    connect(selection_,&QItemSelectionModel::selectionChanged,this,[this]{update_selection();});
    if(previous&&previous.data()!=selection_)previous->deleteLater();
    tree_->setRootIndex({});items_->setRootIndex({});
}

void LibraryView::browse_disks(const QStringList& roots,bool refresh){
    if(!automatic_){
        automatic_=true;disk_scope_.clear();pending_file_.clear();thumbnails_->reset();
        use_model(catalog_proxy_);
    }
    if(!disk_scope_.isEmpty()&&!roots.contains(disk_scope_,Qt::CaseInsensitive))disk_scope_.clear();
    catalog_->start(roots,[](const QString& name){return matches_media(name,Mode::All);},refresh);
    catalog_proxy_->sort(sort_column_,sort_order_);
    select_mode(mode_==Mode::Folders||mode_==Mode::Indexed?Mode::All:mode_);
    discovery_status_->start();
}

void LibraryView::select_disk(const QString& root){
    if(!automatic_)return;
    if(!root.isEmpty()&&!catalog_->roots().contains(root,Qt::CaseInsensitive))return;
    disk_scope_=root;apply_filters();discovery_status_->start();
}

bool LibraryView::discovery_running()const{return automatic_&&catalog_->running();}

bool LibraryView::allows_source(const QString& source)const{
    if(!automatic_)return within_root(root_,source);
    const QFileInfo info(source);
    if(!info.isFile()||media_discovery_policy::excluded_entry(info)||!matches_media(info.fileName(),Mode::All)||!catalog_->pathIndex(info.absoluteFilePath()).isValid())return false;
    for(const auto& root:catalog_->roots())if(media_discovery_policy::allowed_relative_path(root,info.absoluteFilePath())&&within_root(root,source))return true;
    return false;
}

void LibraryView::set_library(const QString& path){
    const bool wasAutomatic=automatic_;
    if(automatic_){automatic_=false;catalog_->stop();discovery_status_->stop();disk_scope_.clear();root_.clear();current_.clear();pending_file_.clear();thumbnails_->reset();use_model(proxy_);}
    const QFileInfo info(path);
    const auto next=path.trimmed().isEmpty()||!info.isDir()?QString():info.canonicalFilePath();
    if(next==root_&&!wasAutomatic){if(!root_.isEmpty()&&current_!=root_)navigate(root_);return;}
    clear_selection();
    pending_file_.clear();
    root_=next;
    thumbnails_->reset();
    current_.clear();
    set_indexed_location({},{});
    if(!root_.isEmpty())navigate(root_);
    select_mode(mode_);
}

void LibraryView::navigate(const QString& path){
    if(!within_root(root_,path)||!QFileInfo(path).isDir())return;
    clear_selection();
    current_=QFileInfo(path).canonicalFilePath();
    static_cast<LibraryMediaProxy*>(proxy_)->set_scope(current_,mode_,types_->currentData().toString());
    const auto index=proxy_->mapFromSource(model_->setRootPath(current_));
    tree_->setRootIndex(index);
    items_->setRootIndex(index);
    location_->setText(QDir::toNativeSeparators(current_));
    location_->setToolTip(current_);
}

void LibraryView::apply_filters(){
    if(automatic_){clear_selection();static_cast<CatalogProxy*>(catalog_proxy_)->scope(mode_,disk_scope_,types_->currentData().toString());thumbnails_->set_active(true);update_grid();return;}
    const auto flags=QDir::Dirs|QDir::AllDirs|QDir::NoDotAndDotDot|QDir::NoSymLinks;
    model_->setFilter(mode_==Mode::Folders?flags:flags|QDir::Files);
    const auto extension=types_->currentData().toString();
    clear_selection();
    thumbnails_->set_active(mode_!=Mode::Indexed&&(automatic_||!root_.isEmpty()));
    // The proxy owns media classification. Keep directory ancestry in the
    // filesystem model and avoid a second, potentially divergent wildcard rule.
    static_cast<LibraryMediaProxy*>(proxy_)->set_scope(current_,mode_,extension);
    if(!current_.isEmpty()){const auto index=proxy_->mapFromSource(model_->index(current_));tree_->setRootIndex(index);items_->setRootIndex(index);}
    update_grid();
}

void LibraryView::select_mode(Mode mode){
    pending_file_.clear();
    mode_=mode;
    type_bar_->setVisible(mode==Mode::FileTypes);
    types_->setVisible(mode==Mode::FileTypes);
    apply_filters();
    arrangement_->setEnabled(mode!=Mode::Indexed);
    sort_->setEnabled(mode!=Mode::Indexed);
    if(mode==Mode::Indexed){
        content_->setCurrentIndex(2);
        return;
    }
    if(automatic_){location_->setText(disk_scope_.isEmpty()?QString("All disks"):QDir::toNativeSeparators(disk_scope_));content_->setCurrentIndex(1);return;}
    if(root_.isEmpty()){
        location_->setText("No library selected");
        location_->setToolTip({});
        content_->setCurrentIndex(0);
    }else{
        if(!within_root(root_,current_))navigate(root_);
            content_->setCurrentIndex(1);
    }
}

void LibraryView::set_indexed_location(const QString& root,const QString& count){
    const bool valid=!root.isEmpty()&&within_root(root_,root)&&within_root(root,root_)&&!count.isEmpty();
    index_location_->setText(valid?QDir::toNativeSeparators(root):QString("No completed index"));
    index_count_->setText(valid?QString("Indexed files: %1 (image/video review)").arg(count):QString());
}

void LibraryView::set_preview_command(LibraryDetails::PreviewCommand command){
    details_->set_preview_command(command);
    details_->set_preview_cache([this](const QString& source){return thumbnails_->thumbnail(source);},
        [this](const QString& source,const QPixmap& pixmap){thumbnails_->remember(source,pixmap);},
        [this](const QString& source){return thumbnails_->in_flight(source);},
        [this](const QString& source){thumbnails_->reserve(source);});
    thumbnails_->configure(std::move(command),[this](const QString& source){
        return matches_media(QFileInfo(source).fileName(),Mode::All)&&allows_source(source);
    });
}

void LibraryView::update_grid(){
    if(!thumbnail_view_||!items_||!details_)return;
    const int columns=details_->isHidden()?8:6;
    // Leave a small trailing gutter for Qt icon-mode inclusive wrap bounds.
    const int available=qMin(items_->viewport()->width(),items_->maximumViewportSize().width());
    const int width=qMax(1,(available-12)/columns);
    const bool audio_grid=mode_==Mode::Audio||(mode_==Mode::FileTypes&&patterns(Mode::Audio).contains(types_->currentData().toString()));
    const int extent=qMax(12,qMin(audio_grid?82:112,width-16));
    const QSize icon(extent,extent),grid(width,extent+(audio_grid?52:60));
    if(items_->iconSize()!=icon)items_->setIconSize(icon);
    if(items_->gridSize()!=grid)items_->setGridSize(grid);
}

void LibraryView::clear_selection(){
    selection_->clearSelection();
    selection_->clearCurrentIndex();
    details_->clear();
    QTimer::singleShot(0,this,[this]{update_grid();});
    items_->viewport()->update();
    tree_->viewport()->update();
}

void LibraryView::update_selection(){
    const auto indexes=selection_->selectedIndexes();
    if(indexes.isEmpty()){details_->clear();return;}
    const auto entry=indexes.first().siblingAtColumn(0);
    for(const auto& index:indexes)if(index.siblingAtColumn(0)!=entry){details_->clear();return;}
    if(automatic_){const auto file=catalog_->fileInfo(catalog_proxy_->mapToSource(entry));if(!allows_source(file.absoluteFilePath())){details_->clear();return;}details_->select_file(file.absoluteFilePath());QTimer::singleShot(0,this,[this]{update_grid();});return;}
    const auto nativeIndex=proxy_->mapToSource(entry);
    const auto source=model_->filePath(nativeIndex);
    if(!nativeIndex.isValid()||!within_root(root_,source)||model_->isDir(nativeIndex)){details_->clear();return;}
    details_->select_file(source);
    QTimer::singleShot(0,this,[this]{update_grid();});
}

void LibraryView::select_file(const QString& source){
    const QFileInfo info(source);
    if(automatic_){if(!allows_source(source))return;select_mode(Mode::All);const auto index=catalog_proxy_->mapFromSource(catalog_->pathIndex(info.absoluteFilePath()));if(index.isValid()){selection_->setCurrentIndex(index,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);tree_->scrollTo(index);items_->scrollTo(index);}return;}
    if(!info.isFile()||info.isSymLink()||!matches_media(info.fileName(),Mode::All)||!within_root(root_,source))return;
    select_mode(Mode::All);
    navigate(info.absolutePath());
    pending_file_=info.canonicalFilePath();
    focus_pending_file();
}

void LibraryView::focus_pending_file(){
    if(pending_file_.isEmpty())return;
    const auto index=proxy_->mapFromSource(model_->index(pending_file_));
    if(!index.isValid()||index.parent()!=tree_->rootIndex())return;
    pending_file_.clear();
    selection_->setCurrentIndex(index,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
    tree_->scrollTo(index);
    items_->scrollTo(index);
}

bool LibraryView::eventFilter(QObject* watched,QEvent* event){
    if((watched==items_->viewport()&&event->type()==QEvent::Resize)||
        (watched==details_&&(event->type()==QEvent::Show||event->type()==QEvent::Hide)))
        QTimer::singleShot(0,this,[this]{update_grid();});
    if(event->type()==QEvent::MouseButtonPress){
        const auto* mouse=static_cast<QMouseEvent*>(event);
        if((watched==tree_->viewport()&&!tree_->indexAt(mouse->position().toPoint()).isValid())||
            (watched==items_->viewport()&&!items_->indexAt(mouse->position().toPoint()).isValid())){
            clear_selection();return true;
        }
    }
    if(event->type()==QEvent::KeyPress&&static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape){
        clear_selection();return true;
    }
    return QWidget::eventFilter(watched,event);
}

#include "../shell/main_window.hpp"

void Window::choose_library_source(){
    pages_->setCurrentIndex(6);
    QStringList roots;
    for(const auto& value:home_->volumes()){const auto root=value.toObject().value("root").toString();if(!root.isEmpty())roots<<root;}
    library_view_->browse_disks(roots,!library_view_->discovery_running());library_view_->select_disk({});library_view_->select_mode(LibraryView::Mode::All);
    if(auto* sidebar=findChild<QListWidget*>("folderNavigation")){const QSignalBlocker blocker(sidebar);sidebar->setCurrentRow(1);for(int row=0;row<sidebar->count();++row){auto* item=sidebar->item(row);if(item->flags().testFlag(Qt::ItemIsSelectable))item->setData(Qt::UserRole+4,row==1);}sidebar->viewport()->update();}
    if(roots.isEmpty()&&!home_->busy())home_->refresh();
}


void Window::build_library(){
    auto* layout=create_page(QString(),"libraryPage",DesktopGlyph::Folder);
    library_view_=new LibraryView;
    layout->addWidget(library_view_,1);
    auto* detail_panel=library_view_->findChild<QFrame*>("libraryDetails");
    if(auto* detail=dynamic_cast<LibraryDetails*>(detail_panel)){
        detail->set_analysis_command([this](const QString& source,const QString& kind){
            if(!library_view_->allows_source(source))return QStringList();
            return QStringList{QCoreApplication::applicationFilePath(),"--library-analysis",source,kind,bin_->text().trimmed()};
        });
    }
    library_view_->set_preview_command([this](const QString& source){
        const auto extension="*."+QFileInfo(source).suffix().toLower();
        const bool audio=LibraryView::patterns(LibraryView::Mode::Audio).contains(extension);
        const bool video=is_video(source);
        if(!LibraryView::patterns(LibraryView::Mode::Images).contains(extension)&&!video&&!audio)return QStringList();
        return QStringList{QCoreApplication::applicationFilePath(),"--library-thumbnail",source,
            audio?"audio":video?"video":"image",bin_->text().trimmed()};
    });
    connect(library_,&QLineEdit::textChanged,this,[this]{
        library_view_->set_library(library_->text());
        refresh_library_index();
    });
    library_view_->set_library(library_->text());
}

void Window::refresh_library_index(){
    if(!library_view_)return;
    const bool valid=dashboard_source_&&dashboard_source_->text()=="Completed review"&&dashboard_values_.size()==4;
    library_view_->set_indexed_location(valid?review_root_:QString(),valid?dashboard_values_.first()->text():QString());
}
