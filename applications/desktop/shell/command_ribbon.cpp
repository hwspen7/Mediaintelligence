#include "main_window.hpp"
#include "../components/ribbon_button.hpp"

void Window::build_ribbon(QHBoxLayout* ribbon_layout){
        const auto invoke=[this](int page_index,const QString& key){
            pages_->setCurrentIndex(page_index);
            if(!key.isEmpty()){
                if(auto* target=findChild<QPushButton*>(key);target&&target->isEnabled())target->click();
            }
        };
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
        const auto popup=[](QToolButton* button){
            auto* menu=new QMenu(button);
            button->setMenu(menu);
            button->setPopupMode(QToolButton::InstantPopup);
            return menu;
        };
        const auto entry=[this,invoke](QMenu* menu,const QString& title,int page_index,const QString& key,const QString& object=QString()){
            auto* menu_action=menu->addAction(title);
            if(!object.isEmpty())menu_action->setObjectName(object);
            connect(menu_action,&QAction::triggered,this,[invoke,page_index,key]{invoke(page_index,key);});
            return menu_action;
        };
        const auto divider=[ribbon_layout]{
            auto* line=new QFrame;
            line->setObjectName("ribbonDivider");
            line->setFixedSize(1,42);
            ribbon_layout->addWidget(line);
        };

        auto* home_command=command("Home","commandHome",DesktopGlyph::Home,"Storage overview");
        connect(home_command,&QToolButton::clicked,this,[this]{pages_->setCurrentIndex(7);});
        auto* library_command=command("Library","commandLibrary",DesktopGlyph::Folder,"Open a folder or file");
        connect(library_command,&QToolButton::clicked,this,[this]{choose_library_source();});
        auto* scan_menu=popup(command("Scan","commandScan",DesktopGlyph::Scan,"Start a media analysis"));
        connect(scan_menu->addAction("Quick Scan"),&QAction::triggered,this,[this]{pages_->setCurrentIndex(7);home_->scan();});
        entry(scan_menu,"Library scan...",1,"scanLibrary");
        connect(scan_menu->addAction("Advanced library scan..."),&QAction::triggered,this,[this]{scan_library(true);});
        connect(scan_menu->addAction("Refresh native index..."),&QAction::triggered,this,[this]{refresh_native_index(false);});
        connect(scan_menu->addAction("Rebuild native index..."),&QAction::triggered,this,[this]{refresh_native_index(true);});
        connect(scan_menu->addAction("Exact duplicate scan..."),&QAction::triggered,this,[this]{inspect_exact_duplicates();});
        connect(scan_menu->addAction("Read-only media inventory..."),&QAction::triggered,this,[this]{inspect_read_only_inventory();});
        entry(scan_menu,"Audio similarity scan...",3,"scanAudioLibrary");
        auto* review_menu=popup(command("Review","commandReview",DesktopGlyph::Review,"Review analysis evidence"));
        entry(review_menu,"Review workspace",1,QString());
        entry(review_menu,"Match overview",0,QString());
        entry(review_menu,"Open library review...",1,"openReview");
        entry(review_menu,"Open audio review...",3,"openAudioEvidence");
        connect(review_menu->addAction("Match evidence..."),&QAction::triggered,this,[this]{show_matches();});
        review_menu->addSeparator();
        entry(review_menu,"Keeper recommendations...",1,"keeperRecommendations","commandKeeperAdvice")->setEnabled(false);
        divider();

        auto* compare_command=command("Compare","commandCompare",DesktopGlyph::Compare,"Compare selected media");
        connect(compare_command,&QToolButton::clicked,this,[invoke]{invoke(1,"comparePreviews");});
        compare_command->setEnabled(false);
        auto* image_menu=popup(command("Image","commandImage",DesktopGlyph::Image,"Image analysis and evidence"));
        entry(image_menu,"Image workspace",2,QString());
        entry(image_menu,"Evidence heatmaps...",2,"imageHeatmaps");
        entry(image_menu,"Native pixel precision...",2,"imagePrecision");
        connect(image_menu->addAction("Image quality..."),&QAction::triggered,this,[this]{inspect_quality(false);});
        connect(image_menu->addAction("Native sequence frames..."),&QAction::triggered,this,[this]{inspect_sequence(false);});
        connect(image_menu->addAction("Sequence semantic comparison..."),&QAction::triggered,this,[this]{inspect_sequence(true);});
        connect(image_menu->addAction("More image analysis..."),&QAction::triggered,this,[this]{open_advanced_analysis(0);});
        connect(image_menu->addAction("Export native image evidence..."),&QAction::triggered,this,[this]{export_native_evidence(0);});
        auto* video_menu=popup(command("Video","commandVideo",DesktopGlyph::Video,"Native video analysis"));
        connect(video_menu->addAction("Video quality..."),&QAction::triggered,this,[this]{inspect_quality(true);});
        connect(video_menu->addAction("Video contact sheet..."),&QAction::triggered,this,[this]{inspect_video_contact();});
        connect(video_menu->addAction("Timeline and edit analysis..."),&QAction::triggered,this,[this]{open_advanced_analysis(1);});
        connect(video_menu->addAction("Export video frame signatures..."),&QAction::triggered,this,[this]{export_native_evidence(1);});
        entry(video_menu,"Compare selected video frames",1,"comparePreviews","commandVideoCompare")->setEnabled(false);
        auto* audio_menu=popup(command("Audio","commandAudio",DesktopGlyph::Audio,"Audio analysis and evidence"));
        entry(audio_menu,"Audio workspace",3,QString());
        entry(audio_menu,"Audio similarity scan...",3,"scanAudioLibrary");
        connect(audio_menu->addAction("Advanced audio scan..."),&QAction::triggered,this,[this]{scan_audio_library(true);});
        connect(audio_menu->addAction("Native audio library review..."),&QAction::triggered,this,[this]{inspect_native_audio_library();});
        entry(audio_menu,"Open audio review...",3,"openAudioEvidence");
        entry(audio_menu,"Audio quality...",3,"audioQuality");
        entry(audio_menu,"More audio analysis...",3,"advancedAudio");
        connect(audio_menu->addAction("Export audio fingerprint..."),&QAction::triggered,this,[this]{export_native_evidence(2);});
#ifdef MEDIA_AUDIO_PLAYBACK
        entry(audio_menu,"A/B audition...",3,"audioAudition");
#endif
        divider();

        auto* archive_menu=popup(command("Archive","commandArchive",DesktopGlyph::Archive,"Reversible archive and transfer"));
        entry(archive_menu,"Archive selected candidate...",1,"archiveSelected","commandArchiveSelected")->setEnabled(false);
        entry(archive_menu,"Archive exact group...",1,"archiveExactGroup","commandArchiveExact")->setEnabled(false);
        archive_menu->addSeparator();
        entry(archive_menu,"Cross-volume plan...",4,"crossVolumePlan");
        entry(archive_menu,"Cross-volume operation...",4,"crossVolumeOperation");
        auto* rename_command=command("Rename","commandRename",DesktopGlyph::Rename,"Preview and approve a batch rename");
        connect(rename_command,&QToolButton::clicked,this,[invoke]{invoke(4,"batchRename");});
        auto* recovery_menu=popup(command("Recovery","commandRecovery",DesktopGlyph::Recovery,"Undo and recovery operations"));
        entry(recovery_menu,"Undo archive...",4,"undoArchive");
        entry(recovery_menu,"Undo rename...",4,"undoRename");
        recovery_menu->addSeparator();
        entry(recovery_menu,"Recovery status...",4,"recoveryStatus");
        connect(recovery_menu->addAction("Enroll pending receipt..."),&QAction::triggered,this,[this]{reconcile_history(true);});
        connect(recovery_menu->addAction("Reconcile history tail..."),&QAction::triggered,this,[this]{reconcile_history(false);});
        divider();
        auto* settings_menu=popup(command("Settings","commandSettings",DesktopGlyph::Settings,"Application configuration"));
        entry(settings_menu,"Workspace settings",5,QString());
        connect(settings_menu->addAction("Privacy & Access"),&QAction::triggered,this,[this]{pages_->setCurrentIndex(5);home_->configure();});
        connect(settings_menu->addAction("Engine resource settings..."),&QAction::triggered,this,[this]{inspect_engine_settings();});
        connect(settings_menu->addAction("Storage properties..."),&QAction::triggered,this,[this]{inspect_storage();});
        connect(settings_menu->addAction("Installed image capabilities..."),&QAction::triggered,this,[this]{inspect_format_capabilities();});
        connect(settings_menu->addAction("Verify model identity..."),&QAction::triggered,this,[this]{verify_model_identity();});
        connect(settings_menu->addAction("Diagnostics"),&QAction::triggered,this,[this]{if(diagnostics_)diagnostics_->show();});
        ribbon_layout->addStretch();
        update_overview_detail();
}

