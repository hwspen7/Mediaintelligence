#include "library.hpp"
#include <QtWidgets>
#include <QFileSystemModel>
#include <QDir>
#include <QFileInfo>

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
    location_=new QLabel("No library selected");
    location_->setTextFormat(Qt::PlainText);
    location_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    bar->addWidget(location_,1);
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
    content_->addWidget(tree_);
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
    connect(tree_,&QTreeView::doubleClicked,this,[this](const QModelIndex& entry){
        if(model_->isDir(entry))navigate(model_->filePath(entry));
    });
    connect(types_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this](int){apply_filters();});
    select_mode(Mode::All);
}

void LibraryView::set_library(const QString& path){
    const QFileInfo info(path);
    const auto next=path.trimmed().isEmpty()||!info.isDir()?QString():info.canonicalFilePath();
    if(next==root_)return;
    root_=next;
    current_.clear();
    set_indexed_location({},{});
    if(!root_.isEmpty())navigate(root_);
    select_mode(mode_);
}

void LibraryView::navigate(const QString& path){
    if(!within_root(root_,path)||!QFileInfo(path).isDir())return;
    current_=QFileInfo(path).canonicalFilePath();
    const auto index=model_->setRootPath(current_);
    tree_->setRootIndex(index);
    location_->setText(QDir::toNativeSeparators(current_));
    location_->setToolTip(current_);
    up_->setEnabled(current_!=root_);
}

void LibraryView::apply_filters(){
    const auto flags=QDir::Dirs|QDir::AllDirs|QDir::NoDotAndDotDot|QDir::NoSymLinks;
    model_->setFilter(mode_==Mode::Folders?flags:flags|QDir::Files);
    const auto extension=types_->currentData().toString();
    model_->setNameFilters(mode_==Mode::FileTypes&&!extension.isEmpty()?QStringList{extension}:patterns(mode_));
}

void LibraryView::select_mode(Mode mode){
    mode_=mode;
    types_->setVisible(mode==Mode::FileTypes);
    apply_filters();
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

#include "../shell/main_window.hpp"

void Window::build_library(){
    auto* layout=create_page("Media library","libraryPage",DesktopGlyph::Folder);
    auto* bar=new QHBoxLayout;
    auto* choose=new QPushButton("Select library");
    choose->setObjectName("librarySelect");
    mark_primary(choose);
    bar->addWidget(choose);
    bar->addStretch();
    layout->addLayout(bar);
    library_view_=new LibraryView;
    layout->addWidget(library_view_,1);
    connect(choose,&QPushButton::clicked,this,[this]{required_control("chooseLibrary")->click();});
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
