#include "main_window.hpp"

void Window::connect_navigation(QListWidget* navigation,QListWidget* folders,QLabel* folder_title){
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
}

