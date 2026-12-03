#include "main_window.hpp"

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
        case 0:
            folder_title->setText("Library");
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
        case 5:
            folder_title->setText("Settings");
            add("Library and analysis",DesktopGlyph::Folder,"settingsLibrary");
            add("Private storage",DesktopGlyph::Archive,"settingsStorage");
            add("Runtime environment",DesktopGlyph::Settings,"settingsRuntime");
            add("Transaction history",DesktopGlyph::Recovery,"settingsHistory");
            add("Diagnostics",DesktopGlyph::Settings,"openDiagnostics");
            break;
        default:
            folder_title->clear();
            break;
        }
        if(index!=0&&folders->count()>0)folders->setCurrentRow(0);
    };
    connect(pages_,&QStackedWidget::currentChanged,this,[this,rebuild](int index){
        if(index==0)refresh_overview_rows();
        rebuild(index);
    });
    connect(folders,&QListWidget::currentRowChanged,this,[this,folders](int row){
        if(row<0||pages_->currentIndex()!=0)return;
        const int filter=folders->item(row)->data(Qt::UserRole+1).toInt();
        if(filter>=0&&filter<overview_filter_->count())overview_filter_->setCurrentIndex(filter);
    });
    const auto focus_section=[this](QListWidgetItem* item){
        if(!item||pages_->currentIndex()==0)return;
        const auto key=item->data(Qt::UserRole).toString();
        auto* target=pages_->currentWidget()->findChild<QWidget*>(key);
        if(!target)return;
        for(auto* ancestor=target->parentWidget();ancestor;ancestor=ancestor->parentWidget()){
            if(auto* scroll=qobject_cast<QScrollArea*>(ancestor)){scroll->ensureWidgetVisible(target,12,12);break;}
        }
        if(target->isEnabled())target->setFocus(Qt::OtherFocusReason);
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

