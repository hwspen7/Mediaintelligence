#include "library.hpp"
#include <QtWidgets>
#include <QFileSystemModel>
#include <QDir>
#include <QFileInfo>
#include <QMouseEvent>
#include <QKeyEvent>
#include <utility>

QStringList LibraryView::patterns(Mode mode){
    const QStringList images{"*.jpg","*.jpeg","*.png","*.bmp","*.gif","*.webp","*.tif","*.tiff","*.heic","*.heif","*.avif","*.raw","*.dng"};
    const QStringList videos{"*.mp4","*.mkv","*.mov","*.m4v","*.webm","*.avi","*.wmv","*.mpeg","*.mpg","*.mts","*.m2ts","*.3gp"};
    const QStringList audio{"*.wav","*.flac","*.mp3","*.aac","*.m4a","*.ogg","*.opus","*.wma","*.aiff","*.aif","*.alac"};
    switch(mode){
    case Mode::Images:return images;
    case Mode::Videos:return videos;
    case Mode::Audio:return audio;
    default:return images+videos+audio;
    }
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
    auto* bar=new QHBoxLayout;
    up_=new QPushButton("Up");
    up_->setObjectName("libraryUp");
    bar->addWidget(up_);
    bar->addStretch();
    types_=new QComboBox;
    types_->setObjectName("libraryFileTypes");
    types_->addItem("All supported types");
    auto extensions=patterns(Mode::All);
    extensions.sort(Qt::CaseInsensitive);
    for(const auto& pattern:extensions)types_->addItem(pattern.mid(2).toUpper(),pattern);
    types_->hide();
    bar->addWidget(types_);
    layout->addLayout(bar);
    content_=new QStackedWidget;
    auto* empty=new QLabel("Select a media library to browse files.");
    empty->setAlignment(Qt::AlignCenter);
    content_->addWidget(empty);
    model_=new QFileSystemModel(this);
    model_->setReadOnly(true);
    model_->setOption(QFileSystemModel::DontUseCustomDirectoryIcons,true);
    model_->setResolveSymlinks(false);
    model_->setNameFilterDisables(false);
    tree_=new QTreeView;
    tree_->setObjectName("libraryFiles");
    tree_->setModel(model_);
    tree_->setRootIsDecorated(false);
    tree_->setItemsExpandable(false);
    tree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree_->setDragEnabled(false);
    tree_->setAcceptDrops(false);
    tree_->setMouseTracking(true);
    tree_->setUniformRowHeights(true);
    tree_->header()->setSectionResizeMode(0,QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(3,QHeaderView::ResizeToContents);
    auto* browser=new QWidget;
    auto* browser_layout=new QHBoxLayout(browser);
    browser_layout->setContentsMargins(0,0,0,0);
    browser_layout->setSpacing(8);
    auto* views=new QStackedWidget;
    views->setObjectName("libraryArrangements");
    views->addWidget(tree_);
    items_=new QListView;
    items_->setObjectName("libraryItems");
    items_->setModel(model_);
    items_->setModelColumn(0);
    items_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    items_->setDragEnabled(false);
    items_->setAcceptDrops(false);
    items_->setMouseTracking(true);
    items_->setResizeMode(QListView::Adjust);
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
    content_->addWidget(browser);
    footer_=new QWidget(this);
    footer_->setObjectName("libraryFooter");
    auto* footer_layout=new QVBoxLayout(footer_);
    footer_layout->setContentsMargins(0,8,0,0);
    footer_layout->setSpacing(5);
    auto* view_title=new QLabel("View");
    view_title->setObjectName("libraryFooterCaption");
    footer_layout->addWidget(view_title);
    arrangement_=new QComboBox;
    arrangement_->setObjectName("libraryArrangement");
    arrangement_->addItems({"Details","List","Icons"});
    footer_layout->addWidget(arrangement_);
    sort_=new QComboBox;
    sort_->setObjectName("librarySort");
    sort_->addItems({"Name","Type","Size","Date modified","Name (Z-A)","Newest first"});
    footer_layout->addWidget(sort_);
    auto* path_title=new QLabel("Current path");
    path_title->setObjectName("libraryFooterCaption");
    footer_layout->addWidget(path_title);
    location_=new QLabel("No library selected");
    location_->setObjectName("libraryCurrentPath");
    location_->setTextFormat(Qt::PlainText);
    location_->setWordWrap(true);
    location_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    location_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    footer_layout->addWidget(location_);
    connect(arrangement_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this,views](int index){
        if(index==0)views->setCurrentIndex(0);
        else{
            items_->setViewMode(index==1?QListView::ListMode:QListView::IconMode);
            items_->setFlow(index==1?QListView::TopToBottom:QListView::LeftToRight);
            items_->setWrapping(index!=1);
            items_->setMovement(QListView::Static);
            items_->setIconSize(index==1?QSize(20,20):QSize(48,48));
            items_->setGridSize(index==1?QSize():QSize(108,86));
            views->setCurrentIndex(1);
        }
    });
    connect(sort_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int index){
        const int column=index==1?2:index==2?1:(index==3||index==5)?3:0;
        model_->sort(column,index>=4?Qt::DescendingOrder:Qt::AscendingOrder);
    });
    connect(selection_,&QItemSelectionModel::selectionChanged,this,[this]{update_selection();});
    connect(model_,&QFileSystemModel::directoryLoaded,this,[this](const QString&){focus_pending_file();});
    connect(model_,&QAbstractItemModel::rowsInserted,this,[this]{focus_pending_file();});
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
    connect(up_,&QPushButton::clicked,this,[this]{
        QDir directory(current_);
        if(directory.cdUp())navigate(directory.absolutePath());
    });
    const auto enter=[this](const QModelIndex& entry){if(model_->isDir(entry))navigate(model_->filePath(entry));};
    connect(tree_,&QTreeView::doubleClicked,this,enter);
    connect(items_,&QListView::doubleClicked,this,enter);
    connect(types_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int){apply_filters();});
    model_->sort(0,Qt::AscendingOrder);
    select_mode(Mode::All);
}

void LibraryView::set_library(const QString& path){
    const QFileInfo info(path);
    const auto next=path.trimmed().isEmpty()||!info.isDir()?QString():info.canonicalFilePath();
    if(next==root_){if(!root_.isEmpty()&&current_!=root_)navigate(root_);return;}
    clear_selection();
    pending_file_.clear();
    root_=next;
    current_.clear();
    set_indexed_location({},{});
    if(!root_.isEmpty())navigate(root_);
    select_mode(mode_);
}

void LibraryView::navigate(const QString& path){
    if(!within_root(root_,path)||!QFileInfo(path).isDir())return;
    clear_selection();
    current_=QFileInfo(path).canonicalFilePath();
    const auto index=model_->setRootPath(current_);
    tree_->setRootIndex(index);
    items_->setRootIndex(index);
    location_->setText(QDir::toNativeSeparators(current_));
    location_->setToolTip(current_);
    up_->setEnabled(current_!=root_);
}

void LibraryView::apply_filters(){
    const auto flags=QDir::Dirs|QDir::AllDirs|QDir::NoDotAndDotDot|QDir::NoSymLinks;
    model_->setFilter(mode_==Mode::Folders?flags:flags|QDir::Files);
    const auto extension=types_->currentData().toString();
    clear_selection();
    model_->setNameFilters(mode_==Mode::All||mode_==Mode::Indexed||mode_==Mode::Folders?QStringList():
        mode_==Mode::FileTypes&&!extension.isEmpty()?QStringList{extension}:patterns(mode_));
}

void LibraryView::select_mode(Mode mode){
    pending_file_.clear();
    mode_=mode;
    types_->setVisible(mode==Mode::FileTypes);
    apply_filters();
    arrangement_->setEnabled(mode!=Mode::Indexed);
    sort_->setEnabled(mode!=Mode::Indexed);
    if(mode==Mode::Indexed){
        content_->setCurrentIndex(2);
        up_->setEnabled(false);
        return;
    }
    if(root_.isEmpty()){
        location_->setText("No library selected");
        location_->setToolTip({});
        up_->setEnabled(false);
        content_->setCurrentIndex(0);
    }else{
        if(!within_root(root_,current_))navigate(root_);
        up_->setEnabled(current_!=root_);
        content_->setCurrentIndex(1);
    }
}

void LibraryView::set_indexed_location(const QString& root,const QString& count){
    const bool valid=!root.isEmpty()&&within_root(root_,root)&&within_root(root,root_)&&!count.isEmpty();
    index_location_->setText(valid?QDir::toNativeSeparators(root):QString("No completed index"));
    index_count_->setText(valid?QString("Indexed files: %1 (image/video review)").arg(count):QString());
}

void LibraryView::set_preview_command(LibraryDetails::PreviewCommand command){
    details_->set_preview_command(std::move(command));
}

void LibraryView::clear_selection(){
    selection_->clearSelection();
    selection_->clearCurrentIndex();
    details_->clear();
}

void LibraryView::update_selection(){
    const auto indexes=selection_->selectedIndexes();
    if(indexes.isEmpty()){details_->clear();return;}
    const auto entry=indexes.first().siblingAtColumn(0);
    for(const auto& index:indexes)if(index.siblingAtColumn(0)!=entry){details_->clear();return;}
    const auto source=model_->filePath(entry);
    if(!within_root(root_,source)||model_->isDir(entry)){details_->clear();return;}
    details_->select_file(source);
}

void LibraryView::select_file(const QString& source){
    const QFileInfo info(source);
    if(!info.isFile()||!within_root(root_,source))return;
    select_mode(Mode::All);
    navigate(info.absolutePath());
    pending_file_=info.canonicalFilePath();
    focus_pending_file();
}

void LibraryView::focus_pending_file(){
    if(pending_file_.isEmpty())return;
    const auto index=model_->index(pending_file_);
    if(!index.isValid()||index.parent()!=tree_->rootIndex())return;
    pending_file_.clear();
    selection_->setCurrentIndex(index,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
    tree_->scrollTo(index);
    items_->scrollTo(index);
}

bool LibraryView::eventFilter(QObject* watched,QEvent* event){
    if(event->type()==QEvent::MouseButtonPress){
        const auto* mouse=static_cast<QMouseEvent*>(event);
        if((watched==tree_->viewport()&&!tree_->indexAt(mouse->position().toPoint()).isValid())||
            (watched==items_->viewport()&&!items_->indexAt(mouse->position().toPoint()).isValid()))clear_selection();
    }
    if(event->type()==QEvent::KeyPress&&static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape){
        clear_selection();return true;
    }
    return QWidget::eventFilter(watched,event);
}

#include "../shell/main_window.hpp"

namespace {
// One dialog accepts either a file or the current/selected directory.
class LibraryPicker final : public QFileDialog {
public:
    explicit LibraryPicker(QWidget* parent,const QString& initial):QFileDialog(parent,"Open library",initial){
        setObjectName("libraryPicker");
        setOption(QFileDialog::DontUseNativeDialog,true);
        setFileMode(QFileDialog::ExistingFile);
        setAcceptMode(QFileDialog::AcceptOpen);
        setNameFilter("All files (*)");
        auto* folder=new QPushButton("Select folder",this);
        folder->setObjectName("libraryPickFolder");
        if(auto* grid=qobject_cast<QGridLayout*>(layout()))grid->addWidget(folder,grid->rowCount(),0,1,grid->columnCount(),Qt::AlignRight);
        else layout()->addWidget(folder);
        connect(folder,&QPushButton::clicked,this,[this]{
            const auto files=selectedFiles();
            const QFileInfo info(files.isEmpty()?QString():files.first());
            folder_=info.isDir()?info.absoluteFilePath():directory().absolutePath();
            QDialog::done(QDialog::Accepted);
        });
    }
    QString chosen() const{return folder_.isEmpty()?selectedFiles().value(0):folder_;}
private:
    QString folder_;
};
}

void Window::choose_library_source(){
    pages_->setCurrentIndex(6);
    LibraryPicker picker(this,library_->text());
    if(picker.exec()!=QDialog::Accepted)return;
    const QFileInfo source(picker.chosen());
    if(!source.exists()||(!source.isDir()&&(!source.isFile()||source.isSymLink())))return;
    if(auto* sidebar=findChild<QListWidget*>("folderNavigation"))sidebar->setCurrentRow(1);
    if(source.isDir()){
        library_->setText(source.canonicalFilePath());
        library_view_->set_library(source.canonicalFilePath());
        library_view_->select_mode(LibraryView::Mode::All);
    }else if(source.isFile()&&!source.isSymLink()){
        library_->setText(source.absolutePath());
        library_view_->set_library(source.absolutePath());
        library_view_->select_file(source.absoluteFilePath());
    }
}


void Window::build_library(){
    auto* layout=create_page("Media library","libraryPage",DesktopGlyph::Folder);
    library_view_=new LibraryView;
    layout->addWidget(library_view_,1);
    library_view_->set_preview_command([this](const QString& source){
        const auto extension="*."+QFileInfo(source).suffix().toLower();
        if(!LibraryView::patterns(LibraryView::Mode::Images).contains(extension)&&!is_video(source))return QStringList();
        if(workspace_->text().trimmed().isEmpty()||bin_->text().trimmed().isEmpty()||
            !QFileInfo(path(workspace_)).isDir()||!QFileInfo(exe("media_cli")).isFile()||
            process_.state()!=QProcess::NotRunning)return QStringList();
        auto args=worker_args(source);
        if(args.isEmpty())return QStringList();
        args[0]+="-preview-appcontainer";
        args.prepend(exe("media_cli"));
        return args;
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
