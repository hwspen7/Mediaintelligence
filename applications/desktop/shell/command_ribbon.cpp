#include "main_window.hpp"
#include "../components/ribbon_button.hpp"

void Window::build_ribbon(QHBoxLayout* ribbon_layout){
        const auto command=[ribbon_layout](const QString& label,const QString& object,DesktopGlyph glyph,const QString& description){
            auto* button=new RibbonButton;
            button->setObjectName(object);
            button->setFixedWidth(76);
            button->setText(label);
            button->setToolTip(description);
            button->setAccessibleName(label);
            button->setIcon(desktop_icon(glyph,QColor("#771719")));
            ribbon_layout->addWidget(button);
            return button;
        };
        const auto divider=[ribbon_layout]{
            auto* line=new QFrame;
            line->setObjectName("ribbonDivider");
            line->setFixedSize(1,42);
            ribbon_layout->addWidget(line);
        };

        auto* home_command=command("Home","commandHome",DesktopGlyph::Home,"Storage overview");
        connect(home_command,&QToolButton::clicked,this,[this]{pages_->setCurrentIndex(7);});
        auto* library_command=command("Library","commandLibrary",DesktopGlyph::Folder,"Browse the selected media library");
        connect(library_command,&QToolButton::clicked,this,[this]{choose_library_source();});
        auto* scan_command=command("Scan","commandScan",DesktopGlyph::Scan,"Batch media discovery and inventory");
        connect(scan_command,&QToolButton::clicked,this,[this]{pages_->setCurrentIndex(scan_page_index_);update_scan_path();});
        auto* review=command("Review","commandReview",DesktopGlyph::Review,"Review current Library results");
        connect(review,&QToolButton::clicked,this,[this]{open_current_review();});
        divider();
        const auto service=[this,command](const QString& name,DesktopGlyph glyph,int kind){
            auto* button=command(name,"command"+name,glyph,name+" workspace");
            connect(button,&QToolButton::clicked,this,[this,kind]{select_service(kind);});
        };
        auto* analysis=command("Analysis","commandAnalysis",DesktopGlyph::Analysis,"Image, video and audio analysis");
        connect(analysis,&QToolButton::clicked,this,[this]{
            int kind=analysis_kind_;
            if(pages_->currentIndex()==6){
                const auto mode=library_view_->mode();
                if(mode==LibraryView::Mode::Images)kind=ImageService;
                else if(mode==LibraryView::Mode::Videos)kind=VideoService;
                else if(mode==LibraryView::Mode::Audio)kind=AudioService;
            }
            select_service(kind);
        });
        divider();
        service("Archive",DesktopGlyph::Archive,ArchiveService);
        service("Rename",DesktopGlyph::Rename,RenameService);
        service("Recovery",DesktopGlyph::Recovery,RecoveryService);
        divider();
        auto* settings_command=command("Settings","commandSettings",DesktopGlyph::Settings,"Application configuration");
        connect(settings_command,&QToolButton::clicked,this,[this]{pages_->setCurrentIndex(5);});
        ribbon_layout->addStretch();
        update_overview_detail();
}

