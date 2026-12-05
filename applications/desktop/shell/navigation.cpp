#include "main_window.hpp"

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
    const auto syncLibrary=[this,folders]{
        if(pages_->currentIndex()!=6)return;
        const auto path=disk_path(library_->text());
        for(int row=0;row<folders->count();++row){
            auto* item=folders->item(row);
            if(!item->flags().testFlag(Qt::ItemIsSelectable))continue;
            const auto root=item->data(diskRootRole).toString();
            const bool active=root.isEmpty()?item->data(Qt::UserRole+1).toInt()==static_cast<int>(library_view_->mode()):
                path.compare(disk_path(root),Qt::CaseInsensitive)==0;
            item->setData(libraryActiveRole,active);
        }
        folders->viewport()->update();
    };
    const auto rebuild=[this,folders,folder_title,syncLibrary](int index){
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
            for(const auto& value:home_->volumes()){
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
            caption("FILTER");
            add("AI categories",DesktopGlyph::Scan,QString());
            auto* aiFilter=folders->item(folders->count()-1);aiFilter->setFlags(Qt::NoItemFlags);aiFilter->setToolTip("AI categories require a supported recognition model.");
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
            add("Quality assessment",DesktopGlyph::Audio,"audioQuality");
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
        if(index!=0&&index!=6&&index!=7&&folders->count()>0)folders->setCurrentRow(0);
    };
    // Disk discovery is shared with Home; never grant Quick Scan access implicitly.
    home_->bind_navigation([this,rebuild,folders]{
        if(pages_->currentIndex()!=6)return;
        const auto path=disk_path(library_->text());
        for(int row=0;row<folders->count();++row){
            const auto* item=folders->item(row);const auto root=item->data(diskRootRole).toString();
            if(root.isEmpty()||path.compare(disk_path(root),Qt::CaseInsensitive)!=0)continue;
            const auto previousId=item->data(diskIdentityRole).toString();bool same=false;
            for(const auto& value:home_->volumes()){const auto disk=value.toObject();
                if(disk.value("root").toString()==root&&disk.value("volume_id").toString()==previousId){same=true;break;}}
            if(!same)library_->clear();
            break;
        }
        rebuild(6);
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
        if(pages_->currentIndex()==7)return;
        if(pages_->currentIndex()==5){settings_pages_->setCurrentIndex(row);return;}
        if(pages_->currentIndex()!=0)return;
        if(filter>=0&&filter<overview_filter_->count())overview_filter_->setCurrentIndex(filter);
    });
    const auto focus_section=[this](QListWidgetItem* item){
        if(!item||pages_->currentIndex()==0||pages_->currentIndex()==5||pages_->currentIndex()==6||pages_->currentIndex()==7)return;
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
        connect(overview_compare_,&QPushButton::clicked,this,[this]{
            pages_->setCurrentIndex(1);
            if(auto* button=findChild<QPushButton*>("comparePreviews"))button->click();
        });
        connect(overview_archive_,&QPushButton::clicked,this,[this]{
            pages_->setCurrentIndex(1);
            if(auto* button=findChild<QPushButton*>("archiveSelected"))button->click();
        });
}

