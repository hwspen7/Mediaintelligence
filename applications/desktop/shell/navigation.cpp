#include "main_window.hpp"

namespace {
QIcon home_dot(bool selected){
    QPixmap pixmap(18,18);pixmap.fill(Qt::transparent);QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(selected?"#771719":"#b9afb0"));painter.drawEllipse(QRectF(4,4,10,10));
    return QIcon(pixmap);
}
}

void Window::connect_navigation(QListWidget* folders,QLabel* folder_title){
    // The ribbon owns global navigation. The single sidebar shows only the
    // active workspace's local filters and section links.
    const auto rebuild=[this,folders,folder_title](int index){
        const QSignalBlocker blocker(folders);
        folders->clear();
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
            caption("LOCATIONS");
            local("Folders",DesktopGlyph::Folder,LibraryView::Mode::Folders);
            local("Indexed locations",DesktopGlyph::Archive,LibraryView::Mode::Indexed);
            caption("FILTERS");
            add("Recently added",DesktopGlyph::Recovery,QString());
            auto* recent=folders->item(folders->count()-1);
            recent->setFlags(Qt::NoItemFlags);
            recent->setToolTip("Library addition timestamps are not recorded yet.");
            local("File types",DesktopGlyph::Files,LibraryView::Mode::FileTypes);
            for(int row=0;row<folders->count();++row){
                auto* item=folders->item(row);
                if(item->flags().testFlag(Qt::ItemIsSelectable)&&item->data(Qt::UserRole+1).toInt()==static_cast<int>(library_view_->mode())){
                    folders->setCurrentRow(row);break;
                }
            }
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
        case 7: {
            folder_title->setText("MediaIntelligence");
            auto* caption=new QListWidgetItem("HOME",folders);
            caption->setFlags(Qt::NoItemFlags);
            caption->setSizeHint(QSize(0,29));
            auto caption_font=caption->font();caption_font.setPointSize(8);caption_font.setWeight(QFont::Medium);caption->setFont(caption_font);
            add("All Storage",DesktopGlyph::Home,QString());
            for(const auto& entry:home_->volumes()){
                const auto volume=entry.toObject();
                const auto root=volume.value("root").toString();
                auto name=volume.value("label").toString();if(name.isEmpty())name="Local disk";
                add(name+" ("+root.left(2)+")",DesktopGlyph::Archive,root);
            }
            for(int row=1;row<folders->count();++row)folders->item(row)->setIcon(home_dot(false));
            int selected=1;
            for(int row=2;row<folders->count();++row)
                if(folders->item(row)->data(Qt::UserRole).toString()==home_->selected_volume())selected=row;
            folders->setCurrentRow(selected);
            folders->item(selected)->setIcon(home_dot(true));
            break;
        }
        case 5:
            folder_title->setText("Settings");
            add("Privacy & Access",DesktopGlyph::Settings,"settingsPrivacyPage");
            add("Media library",DesktopGlyph::Folder,"settingsLibraryPage");
            add("Model inference",DesktopGlyph::Image,"settingsModelsPage");
            add("Private workspace",DesktopGlyph::Archive,"settingsWorkspacePage");
            add("Private quarantine",DesktopGlyph::Archive,"settingsQuarantinePage");
            add("Runtime environment",DesktopGlyph::Settings,"settingsRuntimePage");
            add("Transaction history",DesktopGlyph::Recovery,"settingsHistoryPage");
            add("Storage & formats",DesktopGlyph::Files,"settingsStorageToolsPage");
            add("Diagnostics",DesktopGlyph::Settings,"settingsDiagnosticsPage");
            settings_pages_->setCurrentIndex(0);
            break;
        default:
            folder_title->clear();
            break;
        }
        if(index!=0&&index!=6&&index!=7&&folders->count()>0)folders->setCurrentRow(0);
    };
    home_->bind_navigation([this,rebuild]{if(pages_->currentIndex()==7)rebuild(7);});
    connect(pages_,&QStackedWidget::currentChanged,this,[this,rebuild](int index){
        if(index==0)refresh_overview_rows();
        if(index==6)refresh_library_index();
        rebuild(index);
    });
    connect(folders,&QListWidget::currentRowChanged,this,[this,folders](int row){
        if(row<0||!folders->item(row)->flags().testFlag(Qt::ItemIsSelectable))return;
        const int filter=folders->item(row)->data(Qt::UserRole+1).toInt();
        if(pages_->currentIndex()==6){
            library_view_->select_mode(static_cast<LibraryView::Mode>(filter));return;
        }
        if(pages_->currentIndex()==7){
            for(int index=1;index<folders->count();++index)folders->item(index)->setIcon(home_dot(index==row));
            home_->select_volume(folders->item(row)->data(Qt::UserRole).toString());return;
        }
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

