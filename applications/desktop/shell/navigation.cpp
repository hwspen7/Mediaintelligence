#include "main_window.hpp"
#include "library_disk_paging.hpp"

namespace {
constexpr int diskRootRole=Qt::UserRole+2;
constexpr int diskIdentityRole=Qt::UserRole+3;
constexpr int libraryActiveRole=Qt::UserRole+4;
class LibraryNavigationDelegate final:public QStyledItemDelegate{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        QStyleOptionViewItem state(option);
        const auto active=index.data(libraryActiveRole);
        if(active.isValid())state.state.setFlag(QStyle::State_Selected,active.toBool());
        QStyledItemDelegate::paint(painter,state,index);
    }
};
QString disk_path(const QString& path){return path.isEmpty()?QString():QDir::cleanPath(QDir::fromNativeSeparators(path));}
}

void Window::connect_navigation(QListWidget* folders,QLabel* folder_title){
    // The ribbon owns global navigation. The single sidebar shows only the
    // active workspace's local filters and section links.
    folders->setItemDelegate(new LibraryNavigationDelegate(folders));
    auto* diskPreviousAction=new QAction("‹",folders);diskPreviousAction->setToolTip("Previous disks");
    auto* diskNextAction=new QAction("›",folders);diskNextAction->setToolTip("Next disks");
    folders->setProperty("libraryDiskPage",0);
    const auto syncLibrary=[this,folders]{
        if(pages_->currentIndex()!=6)return;
        const auto path=disk_path(library_->text());
        for(int row=0;row<folders->count();++row){
            auto* item=folders->item(row);
            if(!item->flags().testFlag(Qt::ItemIsSelectable))continue;
            const auto root=item->data(diskRootRole).toString();
            const bool active=root.isEmpty()?item->data(Qt::UserRole+1).toInt()==static_cast<int>(library_view_->mode()):
                (path.compare(disk_path(root),Qt::CaseInsensitive)==0||path.startsWith(disk_path(root)+(disk_path(root).endsWith('/')?QString():QString("/")),Qt::CaseInsensitive));
            item->setData(libraryActiveRole,active);
        }
        folders->viewport()->update();
    };
    const auto rebuild=[this,folders,folder_title,syncLibrary,diskPreviousAction,diskNextAction](int index){
        const QSignalBlocker blocker(folders);
        folders->clear();
        if(auto* pane=findChild<QWidget*>("folderPane"))pane->setVisible(index!=7);
        const auto add=[folders](const QString& title,DesktopGlyph glyph,const QString& target,int filter=-1){
            auto* item=new QListWidgetItem(desktop_icon(glyph,QColor("#771719")),title,folders);
            item->setData(Qt::UserRole,target);
            item->setData(Qt::UserRole+1,filter);
            item->setSizeHint(QSize(0,36));
            item->setToolTip(title);
        };
        const auto addPath=[this,folders]{
            auto* caption=new QListWidgetItem("PATH",folders);
            caption->setFlags(Qt::NoItemFlags);caption->setSizeHint(QSize(0,25));
            auto font=caption->font();font.setPointSize(8);font.setWeight(QFont::Medium);caption->setFont(font);
            auto* row=new QListWidgetItem(folders);row->setFlags(Qt::ItemIsEnabled);row->setSizeHint(QSize(0,54));
            auto* holder=new QWidget;auto* layout=new QVBoxLayout(holder);layout->setContentsMargins(8,0,8,0);layout->setSpacing(2);
            auto* label=new QLabel;label->setObjectName("libraryScopePath");label->setTextFormat(Qt::PlainText);
            label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);label->setFixedHeight(20);layout->addWidget(label);
            auto* toggle=new QPushButton("Use current path");toggle->setObjectName("libraryUseCurrentPath");toggle->setCheckable(true);
            toggle->setAccessibleName("Use current Library path for Scan");toggle->setFixedHeight(28);toggle->setIconSize(QSize(32,18));
            toggle->setChecked(use_current_path_);layout->addWidget(toggle);
            folders->setItemWidget(row,holder);
            connect(toggle,&QPushButton::toggled,this,[this](bool checked){use_current_path_=checked;update_scan_path();});
            update_scan_path();
        };
        if(index>=first_service_page_&&index<first_service_page_+ServiceCount){
            const int kind=index-first_service_page_;
            static const QStringList names{"Compare","Image","Video","Audio","Archive","Rename","Recovery"};
            static const QList<DesktopGlyph> icons{DesktopGlyph::Compare,DesktopGlyph::Image,DesktopGlyph::Video,DesktopGlyph::Audio,DesktopGlyph::Archive,DesktopGlyph::Rename,DesktopGlyph::Recovery};
            if(kind>=CompareService&&kind<=AudioService){
                analysis_kind_=kind;folder_title->setText("Analysis");
                int selected=-1;
                for(int medium=ImageService;medium<=AudioService;++medium){
                    auto* heading=new QListWidgetItem(names[medium],folders);
                    heading->setFlags(Qt::NoItemFlags);heading->setSizeHint(QSize(0,27));
                    auto font=heading->font();font.setWeight(QFont::DemiBold);heading->setFont(font);
                    auto* operations=services_[medium].operation;
                    for(int op=0;op<operations->count();++op){
                        add(operations->itemText(op),icons[medium],{},medium*100+op);
                        auto* item=folders->item(folders->count()-1);
                        item->setSizeHint(QSize(0,32));
                        if(medium==kind&&op==operations->currentIndex())selected=folders->count()-1;
                    }
                }
                add("Compare",DesktopGlyph::Compare,{},CompareService*100);
                if(kind==CompareService)selected=folders->count()-1;
                if(selected>=0)folders->setCurrentRow(selected);
                return;
            }
            folder_title->setText(names[kind]);
            auto* operation=services_[kind].operation;
            for(int i=0;i<operation->count();++i)add(operation->itemText(i),icons[kind],{},i);
            folders->setCurrentRow(operation->currentIndex());
            return;
        }
        switch(index){
        case 6: {
            folder_title->setText("Library");
            const auto caption=[folders](const QString& text){
                auto* item=new QListWidgetItem(text,folders);
                item->setFlags(Qt::NoItemFlags);
                item->setSizeHint(QSize(0,25));
                auto caption_font=item->font();
                caption_font.setPointSize(8);
                caption_font.setWeight(QFont::Medium);
                item->setFont(caption_font);
            };
            const auto local=[&](const QString& title,DesktopGlyph glyph,LibraryView::Mode mode){
                add(title,glyph,QString(),static_cast<int>(mode));
            };
            caption("COLLECTION");
            local("All media",DesktopGlyph::Folder,LibraryView::Mode::All);
            local("Images",DesktopGlyph::Image,LibraryView::Mode::Images);
            local("Videos",DesktopGlyph::Video,LibraryView::Mode::Videos);
            local("Audio",DesktopGlyph::Audio,LibraryView::Mode::Audio);
            caption("DISKS");
            const auto volumes=home_->volumes();
            const int count=static_cast<int>(volumes.size());
            const int pageCount=library_disk_paging::page_count(count);
            const int page=library_disk_paging::clamp(folders->property("libraryDiskPage").toInt(),count);
            folders->setProperty("libraryDiskPage",page);
            diskPreviousAction->setEnabled(page>0);diskNextAction->setEnabled(page+1<pageCount);
            if(pageCount>1){
                auto* item=folders->item(folders->count()-1);
                item->setFlags(Qt::ItemIsEnabled);
                auto* heading=new QWidget;heading->setObjectName("libraryDiskPager");
                auto* line=new QHBoxLayout(heading);line->setContentsMargins(10,0,4,0);line->setSpacing(2);
                auto* title=new QLabel("DISKS");title->setFont(item->font());title->setStyleSheet("color:#887979;background:transparent;");line->addWidget(title);line->addStretch(1);
                const auto arrow=[heading,line](QAction* action,const QString& name){
                    auto* button=new QToolButton(heading);button->setObjectName(name);button->setDefaultAction(action);button->setToolButtonStyle(Qt::ToolButtonTextOnly);button->setAutoRaise(true);button->setFixedSize(18,20);
                    button->setStyleSheet("QToolButton {color:#771719;background:transparent;border:0;font-size:16px;} QToolButton:hover {background:#eddfdf;border-radius:4px;} QToolButton:disabled {color:#c8bebe;background:transparent;}");
                    line->addWidget(button);
                };
                arrow(diskPreviousAction,"libraryDiskPrevious");
                auto* indicator=new QLabel(QString("%1/%2").arg(page+1).arg(pageCount));indicator->setObjectName("libraryDiskPageIndicator");indicator->setStyleSheet("font-size:10px;color:#655b5c;background:transparent;");line->addWidget(indicator);
                arrow(diskNextAction,"libraryDiskNext");
                folders->setItemWidget(item,heading);
            }
            for(const auto& value:library_disk_paging::slice(volumes,page)){
                const auto disk=value.toObject();
                const auto root=disk.value("root").toString();
                if(root.isEmpty())continue;
                const auto label=disk.value("label").toString().trimmed();
                const auto title=(label.isEmpty()?QString("Local disk"):label)+" ("+root.left(2)+")";
                add(title,DesktopGlyph::Disk,QString());
                auto* item=folders->item(folders->count()-1);
                item->setData(diskRootRole,root);
                item->setData(diskIdentityRole,disk.value("volume_id").toString());
                item->setToolTip(QDir::toNativeSeparators(root));
            }
            addPath();
            for(int row=0;row<folders->count();++row){
                auto* item=folders->item(row);
                if(item->flags().testFlag(Qt::ItemIsSelectable)&&item->data(diskRootRole).toString().isEmpty()&&item->data(Qt::UserRole+1).toInt()==static_cast<int>(library_view_->mode())){
                    folders->setCurrentRow(row);break;
                }
            }
            syncLibrary();
            break;
        }
        case 0:
            folder_title->setText("Review overview");
            add("All matches",DesktopGlyph::Folder,QString(),0);
            add("Exact matches",DesktopGlyph::Duplicate,QString(),1);
            add("Similar matches",DesktopGlyph::Duplicate,QString(),2);
            folders->setCurrentRow(overview_filter_->currentIndex());
            break;
        case 1:
            folder_title->setText("Review");
            add("Match groups",DesktopGlyph::Review,"reviewGroups");
            add("Evidence",DesktopGlyph::Compare,"selectedQuality");
            add("Archive approval",DesktopGlyph::Archive,"archiveSelected");
            break;
        case 2:
            folder_title->setText("Image");
            add("Evidence heatmaps",DesktopGlyph::Image,"imageHeatmaps");
            break;
        case 3:
            folder_title->setText("Audio");
            add("Similarity review",DesktopGlyph::Audio,"scanAudioLibrary");
            add("Review evidence",DesktopGlyph::Review,"openAudioEvidence");
#ifdef MEDIA_AUDIO_PLAYBACK
            add("A/B audition",DesktopGlyph::Audio,"audioAudition");
#endif
            break;
        case 4:
            folder_title->setText("File operations");
            add("Naming rules",DesktopGlyph::Rename,"batchRename");
            add("Recovery",DesktopGlyph::Recovery,"recoveryStatus");
            add("Cross-volume transfer",DesktopGlyph::Archive,"crossVolumePlan");
            break;
        case scan_page_index_:
            folder_title->setText("Scan");
            add("Exact Duplicates",DesktopGlyph::Duplicate,"commandExactDuplicates",0);
            add("Similar Media",DesktopGlyph::Image,"commandSimilarMedia",1);
            add("Media Inventory",DesktopGlyph::Folder,"commandMediaInventory",2);
            add("Semantic Classification",DesktopGlyph::Scan,"commandSemanticClassification",3);
            addPath();folders->setCurrentRow(scan_kind_);
            break;
        case 7: folder_title->clear();break;
        case 5:
            folder_title->setText("Settings");
            add("Privacy & access",DesktopGlyph::Settings,"settingsPrivacyPage");
            add("Storage locations",DesktopGlyph::Folder,"settingsLocationsPage");
            add("Model inference",DesktopGlyph::Image,"settingsModelsPage");
            add("Runtime & resources",DesktopGlyph::Settings,"settingsRuntimePage");
            add("Transaction history",DesktopGlyph::Recovery,"settingsHistoryPage");
            add("Diagnostics",DesktopGlyph::Settings,"settingsDiagnosticsPage");
            settings_pages_->setCurrentIndex(0);
            break;
        default:
            folder_title->clear();
            break;
        }
        if(index!=0&&index!=6&&index!=7&&index!=scan_page_index_&&folders->count()>0)folders->setCurrentRow(0);
    };
    // Queue the rebuild so the clicked pager widget is not destroyed in its own signal.
    const auto changeDiskPage=[this,folders,rebuild](int delta){
        if(pages_->currentIndex()!=6)return;
        const int current=folders->property("libraryDiskPage").toInt();
        const int next=library_disk_paging::clamp(current+delta,static_cast<int>(home_->volumes().size()));
        if(next==current)return;
        folders->setProperty("libraryDiskPage",next);rebuild(6);
    };
    connect(diskPreviousAction,&QAction::triggered,this,[changeDiskPage]{changeDiskPage(-1);},Qt::QueuedConnection);
    connect(diskNextAction,&QAction::triggered,this,[changeDiskPage]{changeDiskPage(1);},Qt::QueuedConnection);
    // Validate against the full snapshot, including drives on other pages.
    home_->bind_navigation([this,rebuild,previousVolumes=home_->volumes()]()mutable{
        const auto path=disk_path(library_->text());
        const auto currentVolumes=home_->volumes();
        for(const auto& previous:previousVolumes){
            const auto prior=previous.toObject();const auto root=prior.value("root").toString();
            if(root.isEmpty()||(path.compare(disk_path(root),Qt::CaseInsensitive)!=0&&!path.startsWith(disk_path(root)+(disk_path(root).endsWith('/')?QString():QString("/")),Qt::CaseInsensitive)))continue;
            bool same=false;
            for(const auto& value:currentVolumes){const auto disk=value.toObject();
                if(disk.value("root").toString()==root&&disk.value("volume_id")==prior.value("volume_id")){same=true;break;}}
            if(!same)library_->clear();
            break;
        }
        previousVolumes=currentVolumes;
        if(pages_->currentIndex()==6)rebuild(6);
    });
    connect(library_,&QLineEdit::textChanged,this,[syncLibrary](const QString&){syncLibrary();});
    connect(pages_,&QStackedWidget::currentChanged,this,[this,rebuild](int index){
        if(index==0)refresh_overview_rows();
        if(index==6)refresh_library_index();
        rebuild(index);
    });
    const auto selectLibrary=[this,folders,syncLibrary](int row){
        if(row<0||row>=folders->count())return;
        const auto* item=folders->item(row);if(!item->flags().testFlag(Qt::ItemIsSelectable))return;
        const auto root=item->data(diskRootRole).toString();
        if(!root.isEmpty()){
            if(!QFileInfo(root).isDir())return;
            library_->setText(root);library_view_->set_library(root);
        }else{
            const int mode=item->data(Qt::UserRole+1).toInt();
            if(mode>=static_cast<int>(LibraryView::Mode::All)&&mode<=static_cast<int>(LibraryView::Mode::Audio))library_view_->select_mode(static_cast<LibraryView::Mode>(mode));
        }
        syncLibrary();
    };
    connect(folders,&QListWidget::currentRowChanged,this,[this,folders,selectLibrary](int row){
        if(row<0||!folders->item(row)->flags().testFlag(Qt::ItemIsSelectable))return;
        const int filter=folders->item(row)->data(Qt::UserRole+1).toInt();
        if(pages_->currentIndex()==6){
            selectLibrary(row);return;
        }
        if(pages_->currentIndex()>=first_service_page_&&pages_->currentIndex()<first_service_page_+ServiceCount){
            const int kind=pages_->currentIndex()-first_service_page_;
            if(kind>=CompareService&&kind<=AudioService){
                const int medium=filter/100,op=filter%100;
                if(medium<CompareService||medium>AudioService||op<0||op>=services_[medium].operation->count())return;
                if(service_active_||scan_active_||scan_worker_||process_.state()!=QProcess::NotRunning){
                    const QSignalBlocker blocker(folders);
                    for(int i=0;i<folders->count();++i)
                        if(folders->item(i)->flags().testFlag(Qt::ItemIsSelectable)&&
                            folders->item(i)->data(Qt::UserRole+1).toInt()==kind*100+services_[kind].operation->currentIndex()){
                            folders->setCurrentRow(i);break;
                        }
                    return;
                }
                services_[medium].operation->setCurrentIndex(op);
                select_service(medium);
                return;
            }
            auto* operation=services_[kind].operation;
            if(filter>=0&&filter<operation->count()&&operation->isEnabled())operation->setCurrentIndex(filter);
            return;
        }
        if(pages_->currentIndex()==scan_page_index_){if(filter>=0&&filter<4)select_scan_kind(filter);return;}
        if(pages_->currentIndex()==7)return;
        if(pages_->currentIndex()==5){settings_pages_->setCurrentIndex(row);return;}
        if(pages_->currentIndex()!=0)return;
        if(filter>=0&&filter<overview_filter_->count())overview_filter_->setCurrentIndex(filter);
    });
    const auto focus_section=[this](QListWidgetItem* item){
        if(!item||pages_->currentIndex()>=first_service_page_||pages_->currentIndex()==0||pages_->currentIndex()==5||pages_->currentIndex()==6||pages_->currentIndex()==7||pages_->currentIndex()==scan_page_index_)return;
        const auto key=item->data(Qt::UserRole).toString();
        auto* target=pages_->currentWidget()->findChild<QWidget*>(key);
        if(!target)return;
        for(auto* ancestor=target->parentWidget();ancestor;ancestor=ancestor->parentWidget()){
            if(auto* scroll=qobject_cast<QScrollArea*>(ancestor)){scroll->ensureWidgetVisible(target,12,12);break;}
        }
        if(target->isEnabled()){
            target->setFocus(Qt::OtherFocusReason);

        }
    };
    connect(folders,&QListWidget::itemClicked,this,[this,folders,selectLibrary](QListWidgetItem* item){if(pages_->currentIndex()==6&&item&&!item->data(libraryActiveRole).toBool())selectLibrary(folders->row(item));});
    connect(folders,&QListWidget::itemClicked,this,focus_section);
    connect(folders,&QListWidget::itemActivated,this,focus_section);
    connect(overview_filter_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this,folders](int index){
        if(pages_->currentIndex()==0&&index>=0&&index<folders->count()){
            const QSignalBlocker blocker(folders);
            folders->setCurrentRow(index);
        }
        refresh_overview_rows();
    });
    rebuild(pages_->currentIndex());
        connect(overview_queue_,&QListWidget::currentItemChanged,this,[this](QListWidgetItem* current,QListWidgetItem*){
            groups_->setCurrentItem(current?groups_->topLevelItem(current->data(Qt::UserRole).toInt()):nullptr);
            update_overview_detail();
        });
        connect(groups_,&QTreeWidget::currentItemChanged,this,[this](QTreeWidgetItem*,QTreeWidgetItem*){
            update_overview_detail();
        });
        connect(overview_previous_,&QPushButton::clicked,previous_,&QPushButton::click);
        connect(overview_next_,&QPushButton::clicked,next_,&QPushButton::click);
        connect(overview_compare_,&QPushButton::clicked,this,[this]{select_service(CompareService);sync_service_input(CompareService);});
        connect(overview_archive_,&QPushButton::clicked,this,[this]{select_service(ArchiveService);sync_service_input(ArchiveService);});
}

