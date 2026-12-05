#include "../shell/main_window.hpp"
#include <QFileSystemModel>
#include <QSortFilterProxyModel>
#include "../components/evidence_canvas.hpp"

void Window::build_file_operations(){
        auto* transactions=create_page("File Operations","fileOperationsPage",DesktopGlyph::Files);
        auto* rename_actions=create_section(transactions,"Rename");
        auto* rename=create_action_button(rename_actions,"Batch rename","batchRename",0,0);
        mark_primary(rename);
        create_action_button(rename_actions,"Undo rename","undoRename",0,1);
        auto* recovery_actions=create_section(transactions,"Archive and recovery");
        create_action_button(recovery_actions,"Undo recorded archive","undoArchive",0,0);
        create_action_button(recovery_actions,"Recovery status","recoveryStatus",0,1);
        auto* transfer_actions=create_section(transactions,"Cross-volume operations");
        create_action_button(transfer_actions,"Cross-volume plan","crossVolumePlan",0,0);
        create_action_button(transfer_actions,"Cross-volume operation","crossVolumeOperation",0,1);
        transactions->addStretch();

}


#include "../analysis_review.hpp"
#include <QStandardPaths>

namespace {
const QStringList service_names{"Compare","Image","Video","Audio","Archive","Rename","Recovery"};
const QList<QStringList> service_operations{
    {"Compare"},
    {"Evidence heatmaps"},
    {"Timeline analysis","Full-frame analysis","Edit detection","Speed analysis"},
    {"Spectral analysis","Channel analysis","Edit detection"},
    {"Archive reviewed candidate"},
    {"Batch rename"},
    {"Operation status","Undo archive","Undo rename"}
};
QString service_source(const QString& root,const QString& text){
    if(root.isEmpty()||text.trimmed().isEmpty())return {};
    const QFileInfo info(QDir(root).absoluteFilePath(text.trimmed()));
    const auto resolved=info.canonicalFilePath();
    return info.isFile()&&!info.isSymLink()&&!resolved.isEmpty()&&LibraryView::within_root(root,resolved)?resolved:QString();
}
QString image_service_source(const QString& root,const QString& text){
    const auto value=text.trimmed();
    if(value.isEmpty()||(!QDir::isAbsolutePath(value)&&root.isEmpty()))return {};
    const QFileInfo info(QDir::isAbsolutePath(value)?value:QDir(root).absoluteFilePath(value));
    const auto resolved=info.canonicalFilePath();
    return info.isFile()&&!info.isSymLink()&&!resolved.isEmpty()&&LibraryDetails::media_kind(resolved)=="image"?resolved:QString();
}
QString request_id(){return QUuid::createUuid().toString(QUuid::Id128).toLower();}
}
void Window::build_services(){
    const QList<DesktopGlyph> glyphs{DesktopGlyph::Compare,DesktopGlyph::Image,DesktopGlyph::Video,DesktopGlyph::Audio,
        DesktopGlyph::Archive,DesktopGlyph::Rename,DesktopGlyph::Recovery};
    for(int kind=0;kind<ServiceCount;++kind){
        auto& v=services_[kind];auto* column=create_page(QString(),"service"+service_names[kind]+"Page",glyphs[kind]);
        column->setContentsMargins(14,12,14,10);column->setSpacing(9);
        auto* top=new QHBoxLayout;
        v.heading=new QLabel(service_operations[kind].first());v.heading->setObjectName("scanHeading");top->addWidget(v.heading,1);
        v.run=new QPushButton("Run");v.run->setObjectName("service"+service_names[kind]+"Run");mark_primary(v.run);top->addWidget(v.run);column->addLayout(top);
        auto* band=new QFrame;band->setObjectName("scanSourceBand");auto* bandRow=new QHBoxLayout(band);bandRow->setContentsMargins(10,6,10,6);
        auto* icon=new QLabel;icon->setPixmap(desktop_icon(DesktopGlyph::Folder,QColor("#771719")).pixmap(17,17));bandRow->addWidget(icon);
        v.scope=new QLabel;v.scope->setTextFormat(Qt::PlainText);v.scope->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);bandRow->addWidget(v.scope,1);
        auto* sync=new QPushButton("Use Library selection");bandRow->addWidget(sync);column->addWidget(band);
        auto* configPanel=new QFrame;configPanel->setObjectName("scanPanel");auto* form=new QFormLayout(configPanel);form->setContentsMargins(12,8,12,8);form->setSpacing(6);
        v.operation=new QComboBox;v.operation->setObjectName("service"+service_names[kind]+"Operation");v.operation->addItems(service_operations[kind]);form->addRow("Operation",v.operation);
        if(kind==VideoService){
            const QStringList keys{"native-video-summary","stream","edits","variable"};
            for(int i=0;i<keys.size();++i)v.operation->setItemData(i,keys[i]);
        }else if(kind==AudioService){
            const QStringList keys{"spectral","channel","audioedit"};
            for(int i=0;i<keys.size();++i)v.operation->setItemData(i,keys[i]);
        }
        if(kind>=CompareService&&kind<=AudioService)sync->hide();
        if(kind==VideoService||kind==AudioService)configPanel->hide();
        v.source=new QLineEdit;v.source->setObjectName("service"+service_names[kind]+"Source");v.source->setPlaceholderText("File in current Library folder");form->addRow("Source",v.source);
        v.reference=new QLineEdit;v.reference->setPlaceholderText("Reference file in current Library folder");form->addRow("Reference",v.reference);
        v.parameter=new QLineEdit;form->addRow("Options",v.parameter);
        v.files=new QPlainTextEdit;v.files->setPlaceholderText("One file per line, relative to the current Library folder");v.files->setMaximumHeight(96);form->addRow("Files",v.files);
        column->addWidget(configPanel);
        auto* statusRow=new QHBoxLayout;v.status=new QLabel("Select a file in Library");v.status->setTextFormat(Qt::PlainText);v.status->setWordWrap(true);statusRow->addWidget(v.status,1);
        v.approve=new QPushButton("Approve and execute");v.approve->setObjectName("service"+service_names[kind]+"Approve");v.approve->hide();statusRow->addWidget(v.approve);column->addLayout(statusRow);
        auto* resultPanel=new QFrame;resultPanel->setObjectName("scanPanel");auto* resultsLayout=new QVBoxLayout(resultPanel);resultsLayout->setContentsMargins(10,9,10,8);
        v.summary=new QLabel;v.summary->setObjectName("scanSectionHeading");v.summary->setTextFormat(Qt::PlainText);v.summary->setWordWrap(true);resultsLayout->addWidget(v.summary);
        v.results=new QTabWidget;v.results->setObjectName("service"+service_names[kind]+"Results");resultsLayout->addWidget(v.results,1);
        if(kind>=CompareService&&kind<=AudioService){
            auto* body=new QSplitter(Qt::Horizontal);
            auto* collection=new QWidget;auto* listLayout=new QVBoxLayout(collection);
            listLayout->setContentsMargins(0,0,4,0);listLayout->setSpacing(6);
            v.mediaFilter=new QLineEdit;v.mediaFilter->setObjectName("analysisMediaFilter");
            v.mediaFilter->setPlaceholderText("Filter files");v.mediaFilter->setClearButtonEnabled(true);listLayout->addWidget(v.mediaFilter);
            v.mediaFiles=new QListView;v.mediaFiles->setObjectName("analysisMediaFiles");
            v.mediaFiles->setSelectionMode(kind==CompareService?QAbstractItemView::MultiSelection:QAbstractItemView::ExtendedSelection);
            if(kind==ImageService)v.mediaFiles->setSelectionMode(QAbstractItemView::SingleSelection);
            v.mediaFiles->setEditTriggers(QAbstractItemView::NoEditTriggers);
            v.mediaFiles->setUniformItemSizes(true);v.mediaFiles->setAlternatingRowColors(true);
            v.mediaFiles->setIconSize(QSize(48,48));v.mediaFiles->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            listLayout->addWidget(v.mediaFiles,1);collection->setMinimumWidth(190);
            body->addWidget(collection);body->addWidget(resultPanel);body->setStretchFactor(0,0);body->setStretchFactor(1,1);
            body->setSizes({260,780});column->addWidget(body,1);
            connect(v.mediaFilter,&QLineEdit::textChanged,this,[this,kind](const QString& value){
                auto* proxy=qobject_cast<QSortFilterProxyModel*>(services_[kind].mediaFiles->model());
                if(proxy)proxy->setFilterFixedString(value);
            });
        }else column->addWidget(resultPanel,1);
        if(kind>=CompareService&&kind<=AudioService){
            resultPanel->setAutoFillBackground(true);
            v.results->setAutoFillBackground(true);
            v.summary->hide();v.results->tabBar()->setAutoHide(true);
            resultsLayout->setContentsMargins(6,6,6,6);
        }
        connect(sync,&QPushButton::clicked,this,[this,kind]{
            sync_service_input(kind);
            if(kind==VideoService||kind==AudioService){
                auto& view=services_[kind];
                if(view.results->count()==0||view.results->property("configurationRoot").toString()!=view.root)
                    build_advanced_form(kind==VideoService?1:2,view.root);
                else if(auto* config=view.results->widget(0)){
                    if(auto* source=config->findChild<QLineEdit*>("analysisSourcePath"))
                        source->setText(view.source->text());
                    if(auto* reference=config->findChild<QLineEdit*>("analysisReferencePath"))
                        reference->setText(view.reference->text());
                    view.results->setCurrentWidget(config);
                }
            }
        });
        connect(v.operation,qOverload<int>(&QComboBox::currentIndexChanged),this,[this,kind](int){configure_service(kind);});
        const auto reset=[this,kind]{auto& view=services_[kind];view.approval={};refresh_service_controls();};
        for(auto* field:{v.source,v.reference,v.parameter})connect(field,&QLineEdit::textChanged,this,reset);
        connect(v.files,&QPlainTextEdit::textChanged,this,reset);
        connect(v.run,&QPushButton::clicked,this,[this,kind]{service_run(kind);});
        connect(v.approve,&QPushButton::clicked,this,[this,kind]{
            if(service_active_||scan_active_||semantic_running_||process_.state()!=QProcess::NotRunning)return;
            auto action=std::move(services_[kind].approval);services_[kind].approval={};refresh_service_controls();if(action)action();
        });
        configure_service(kind);
    }
}
void Window::configure_service(int kind){
    auto& v=services_[kind];const int op=v.operation->currentIndex();
    v.heading->setText(v.operation->currentText());v.approval={};
    const bool mediaAnalysis=kind>=CompareService&&kind<=AudioService;
    if(mediaAnalysis&&v.results->property("analysisOperation").toString()!=v.operation->currentText()){
        while(v.results->count()){auto* old=v.results->widget(0);v.results->removeTab(0);delete old;}
        v.results->setProperty("analysisOperation",v.operation->currentText());
    }
    auto* form=qobject_cast<QFormLayout*>(v.source->parentWidget()->layout());
    const bool advanced=kind==VideoService||kind==AudioService;
    const auto visible=[form](QWidget* widget,bool show){
        widget->setVisible(show);if(form)if(auto* label=form->labelForField(widget))label->setVisible(show);
    };
    visible(v.operation,!mediaAnalysis);
    visible(v.source,!advanced&&(kind==CompareService||kind==ArchiveService||kind==ImageService));
    visible(v.reference,kind==CompareService||kind==ArchiveService);
    v.source->setReadOnly(mediaAnalysis||kind==ArchiveService);v.reference->setReadOnly(mediaAnalysis||kind==ArchiveService);
    if(v.mediaFiles)v.mediaFiles->setSelectionMode(kind==CompareService||
        (kind==VideoService&&op>=2)||(kind==AudioService&&op>=1)?QAbstractItemView::MultiSelection:QAbstractItemView::SingleSelection);
    visible(v.files,kind==RenameService);
    visible(v.parameter,kind==RenameService||kind==RecoveryService);
    if(kind==RenameService){v.parameter->setPlaceholderText("Filename prefix");if(v.parameter->text().isEmpty())v.parameter->setText("media_");}
    if(kind==RecoveryService)v.parameter->setPlaceholderText("32-character transaction request ID");
    v.run->setText(kind==ArchiveService||kind==RenameService||(kind==RecoveryService&&op!=0)?"Preview":kind==RecoveryService?"Inspect":"Analyze");
    v.status->setText("Select inputs");refresh_service_controls();
}
void Window::sync_analysis_fields(int kind){
    auto& v=services_[kind];
    if((kind==VideoService||kind==AudioService)&&v.results->count()>0){
        auto* config=v.results->widget(0);
        if(auto* source=config->findChild<QLineEdit*>("analysisSourcePath"))source->setText(v.source->text());
        if(auto* reference=config->findChild<QLineEdit*>("analysisReferencePath"))reference->setText(v.reference->text());
    }
}
void Window::sync_service_input(int kind){
    auto& v=services_[kind];v.approval={};
    v.root=library_view_->current_directory();
    const bool analysis=kind>=CompareService&&kind<=AudioService;
    v.scope->setText(analysis?library_view_->analysis_scope_label():
        v.root.isEmpty()?QString("No Library folder selected"):QDir::toNativeSeparators(v.root));v.scope->setToolTip(v.root);
    auto files=library_view_->selected_files();
    if(analysis){
        const auto required=kind==ImageService?LibraryView::Mode::Images:kind==VideoService?LibraryView::Mode::Videos:
            kind==AudioService?LibraryView::Mode::Audio:LibraryView::Mode::All;
        const auto scope=library_view_->analysis_scope_key();
        const bool changed=v.scopeKey!=scope||!v.mediaFiles->model();
        v.scopeKey=scope;v.librarySelection=files;
        if(changed){
            while(v.results->count()){auto* old=v.results->widget(0);v.results->removeTab(0);delete old;}
            v.mediaFilter->clear();
            library_view_->bind_analysis_files(v.mediaFiles,required,kind==CompareService);
            if(auto* selection=v.mediaFiles->selectionModel()){
                connect(selection,&QItemSelectionModel::selectionChanged,this,[this,kind,required]{
                    auto& view=services_[kind];QStringList chosen;
                    for(const auto& index:view.mediaFiles->selectionModel()->selectedRows(0)){
                        const auto file=index.data(QFileSystemModel::FilePathRole).toString();
                        if(library_view_->analysis_matches(file,required,kind==CompareService))chosen<<file;
                    }
                    if(chosen.size()>2){
                        service_status(kind,"Select at most two files");view.source->clear();view.reference->clear();
                    }else{
                        view.source->setText(chosen.isEmpty()?QString():QDir::toNativeSeparators(chosen.first()));
                        view.reference->setText(chosen.size()<2?QString():QDir::toNativeSeparators(chosen[1]));
                        service_status(kind,chosen.isEmpty()?"Select a file":"Select Analyze");
                    }
                    sync_analysis_fields(kind);
                });
            }
        }
        QStringList compatible;
        for(const auto& file:files)if(library_view_->analysis_matches(file,required,kind==CompareService))compatible<<file;
        if(kind==CompareService&&compatible.size()<2){
            const auto* item=groups_->currentItem();
            if(item&&!database_.isEmpty()&&QFileInfo(review_root_).canonicalFilePath()==QFileInfo(v.root).canonicalFilePath()){
                const auto a=item->data(0,Qt::UserRole).toString(),b=item->data(1,Qt::UserRole).toString();
                if(library_view_->analysis_matches(a,required,true)&&library_view_->analysis_matches(b,required,true))compatible={a,b};
            }
        }
        if(changed||!compatible.isEmpty()){
            v.source->setText(compatible.isEmpty()?QString():QDir::toNativeSeparators(compatible.first()));
            v.reference->setText(compatible.size()<2?QString():QDir::toNativeSeparators(compatible[1]));
            library_view_->highlight_analysis_files(v.mediaFiles,compatible);
        }
        sync_analysis_fields(kind);
    }else{
        v.source->setText(files.isEmpty()?QString():QDir::toNativeSeparators(files.first()));
        v.reference->clear();v.files->setPlainText(files.join('\n'));
        if(kind==ArchiveService){
            const auto* item=groups_->currentItem();
            if(item&&!database_.isEmpty()&&QFileInfo(review_root_).canonicalFilePath()==QFileInfo(v.root).canonicalFilePath()){
                v.source->setText(item->data(0,Qt::UserRole).toString());v.reference->setText(item->data(1,Qt::UserRole).toString());
            }
        }
    }
    service_status(kind,v.root.isEmpty()&&kind!=RecoveryService?"Choose a folder in Library":"Select inputs");
    refresh_service_controls();
}
void Window::select_service(int kind){
    if(kind<0||kind>=ServiceCount)return;
    const int index=first_service_page_+kind;
    const int previous=pages_->currentIndex()-first_service_page_;
    const bool analysis=kind>=CompareService&&kind<=AudioService;
    const bool withinAnalysis=analysis&&previous>=CompareService&&previous<=AudioService;
    if(pages_->currentIndex()!=index)pages_->setCurrentIndex(index);
    if(!service_active_||service_owner_!=kind){
        if(services_[kind].root!=library_view_->current_directory()||
            (analysis&&(services_[kind].scopeKey!=library_view_->analysis_scope_key()||
                services_[kind].librarySelection!=library_view_->selected_files()))||
            (!analysis&&!library_view_->selected_files().isEmpty()))
            sync_service_input(kind);
        if(withinAnalysis&&previous!=kind&&services_[kind].source->text().isEmpty()){
            const auto candidate=services_[previous].source->text();
            const auto required=kind==ImageService?LibraryView::Mode::Images:kind==VideoService?LibraryView::Mode::Videos:
                kind==AudioService?LibraryView::Mode::Audio:LibraryView::Mode::All;
            if(library_view_->analysis_matches(candidate,required,kind==CompareService)){
                services_[kind].source->setText(candidate);
                library_view_->highlight_analysis_files(services_[kind].mediaFiles,{candidate});
                sync_analysis_fields(kind);
            }
        }
        if((kind==VideoService||kind==AudioService)&&
            (services_[kind].results->count()==0||services_[kind].results->property("configurationRoot").toString()!=services_[kind].root))
            build_advanced_form(kind==VideoService?1:2,services_[kind].root);
    }
}
void Window::refresh_service_controls(){
    const bool idle=process_.state()==QProcess::NotRunning&&!scan_active_&&!scan_worker_&&!service_active_;
    for(int kind=0;kind<ServiceCount;++kind){
        auto& v=services_[kind];if(!v.run)continue;
        const bool mutation=kind==ArchiveService||kind==RenameService||(kind==RecoveryService&&v.operation->currentIndex()!=0);
        const bool inputAllowed=idle&&(!mutation||!semantic_running_);
        v.run->setEnabled(inputAllowed);
        v.approve->setVisible(static_cast<bool>(v.approval));v.approve->setEnabled(inputAllowed&&static_cast<bool>(v.approval));
        for(auto* field:{v.source,v.reference,v.parameter})field->setEnabled(!service_active_||service_owner_!=kind);
        v.files->setEnabled(!service_active_||service_owner_!=kind);v.operation->setEnabled(!service_active_||service_owner_!=kind);
        if(v.mediaFiles)v.mediaFiles->setEnabled(idle);
        if(v.mediaFilter)v.mediaFilter->setEnabled(idle);
    }
}
void Window::service_status(int kind,const QString& message){
    if(kind>=0&&kind<ServiceCount)services_[kind].status->setText(message.left(600));
}
void Window::service_report(int kind,const QJsonObject& report){
    auto& v=services_[kind];
    const int firstResult=(kind==VideoService||kind==AudioService)&&v.results->count()>0&&
        v.results->widget(0)->findChild<QPushButton*>("advancedServiceRun")?1:0;
    while(v.results->count()>firstResult){auto* page=v.results->widget(firstResult);v.results->removeTab(firstResult);delete page;}
    v.summary->setText(report.value("complete").isBool()&&!report.value("complete").toBool()?"Partial evidence":"Result");
    const QStringList useful{"width","height","duration_ms","sample_count","quality_scope","sample_domain","quality_precision","files","pairs","anchor_count","enrolled","requires_review"};
    auto* panel=new QWidget;auto* column=new QVBoxLayout(panel);auto* facts=new QGridLayout;
    int index=0;
    for(const auto& key:useful){
        const auto value=report.value(key);
        if(value.isUndefined()||value.isNull())continue;
        auto* card=new QFrame;card->setObjectName("scanMetric");auto* box=new QVBoxLayout(card);box->setContentsMargins(10,7,10,7);
        auto* label=new QLabel(analysis_review::label(key));label->setObjectName("scanMetricLabel");box->addWidget(label);
        auto* amount=new QLabel(value.isArray()?QString::number(value.toArray().size()):analysis_review::value(value));amount->setTextFormat(Qt::PlainText);amount->setWordWrap(true);amount->setObjectName("scanMetricValue");box->addWidget(amount);
        facts->addWidget(card,index/3,index%3);++index;
    }
    if(index){column->addLayout(facts);column->addStretch();v.results->addTab(panel,"Overview");}else delete panel;
    QJsonObject remaining=report;
    for(const auto& key:{"quality","native_precision","color_profile","frames","parts","audio","channel_quality","pairs","files"}){
        if(!remaining.contains(key))continue;
        const auto value=remaining.take(key);analysis_review::add_tab(v.results,analysis_review::label(key),QJsonObject{{key,value}});
    }
    analysis_review::add_tab(v.results,"Evidence",remaining);
    if(firstResult&&v.results->count()>firstResult)v.results->setCurrentIndex(firstResult);
    service_status(kind,report.value("complete").isBool()&&!report.value("complete").toBool()?"Partial evidence available":"Completed");
}
void Window::service_start(int kind,const QString& program,const QStringList& arguments,std::function<void(const QByteArray&)> done,const QString& stdout_file){
    if(process_.state()!=QProcess::NotRunning||scan_active_||scan_worker_||service_active_){service_status(kind,"Another operation is running");return;}
    if(!QFileInfo(program).isFile()){service_status(kind,"Required local runtime is unavailable");return;}
    service_active_=true;service_owner_=kind;service_status(kind,"Running");refresh_service_controls();
    start(program,arguments,[this,kind,done=std::move(done)](const QByteArray& bytes){
        service_active_=false;service_owner_=-1;refresh_service_controls();if(done)done(bytes);
    },[this,kind](const QString& error){
        service_active_=false;service_owner_=-1;service_status(kind,error);refresh_service_controls();
    },stdout_file);
}
void Window::service_workspace(int kind,const QString& root,std::function<void()> done){
    configure_default_runtime();
    if(workspace_->text().trimmed().isEmpty()){
        const auto parent=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        if(parent.isEmpty()||!QDir().mkpath(parent)){service_status(kind,"Private storage unavailable");return;}
        workspace_->setText(QDir(parent).filePath("MediaIntelligence-Workspace"));
    }
    const auto ws=QFileInfo(path(workspace_)).absoluteFilePath();
    if(!root.isEmpty()&&(LibraryView::within_root(root,ws)||LibraryView::within_root(ws,root)||root.compare(ws,Qt::CaseInsensitive)==0)){
        service_status(kind,"Workspace must be separate from the Library folder");return;
    }
    const auto check=[this,kind,ws,done]{
        service_start(kind,exe("media_cli"),{"workspace-settings",ws},[this,kind,done](const QByteArray& bytes){
            if(!QRegularExpression("^Generation: [0-9]+\\r?\\nWorkers: [0-9]+\\r?\\nGlobal I/O: [0-9]+\\r?\\nPer-volume I/O: [0-9]+\\r?\\nDatabase pages: [0-9]+\\s*$").match(QString::fromUtf8(bytes)).hasMatch()){
                service_status(kind,"Workspace validation failed");return;
            }
            done();
        });
    };
    if(!QFileInfo::exists(ws))service_start(kind,exe("media_cli"),{"workspace-init",ws},[check](const QByteArray&){check();});
    else if(QFileInfo(ws).isDir()&&!QFileInfo(ws).isSymLink())check();
    else service_status(kind,"Invalid workspace");
}
void Window::service_approve(int kind,const QString& title,const QString& message,std::function<void()> apply){
    auto& v=services_[kind];while(v.results->count()){auto* page=v.results->widget(0);v.results->removeTab(0);delete page;}
    auto* plan=new QPlainTextEdit;plan->setReadOnly(true);plan->setPlainText(message);v.results->addTab(plan,"Plan");
    v.summary->setText(title);v.approval=std::move(apply);service_status(kind,"Review the plan before approving");refresh_service_controls();
}
void Window::open_current_review(){
    const auto report=scan_reports_[1];const auto root=library_view_->current_directory();
    if(!root.isEmpty()&&QFileInfo(report.value("library").toString()).canonicalFilePath()==QFileInfo(root).canonicalFilePath()&&
        QFileInfo(report.value("database").toString()).isFile()){
        database_=report.value("database").toString();review_root_=root;page_offset_=0;load_groups();
    }
    else if(!database_.isEmpty()&&QFileInfo(review_root_).canonicalFilePath()!=QFileInfo(root).canonicalFilePath())invalidate_review();
    pages_->setCurrentIndex(1);
}
void Window::service_run(int kind){
    if(kind<0||kind>=ServiceCount||service_active_||scan_active_||scan_worker_||process_.state()!=QProcess::NotRunning)return;
    auto& v=services_[kind];v.approval={};refresh_service_controls();
    const auto root=v.root;
    const int op=v.operation->currentIndex();
    if(kind!=RecoveryService&&kind!=ImageService&&(root.isEmpty()||root!=library_view_->current_directory())){service_status(kind,"Select the current Library folder");return;}
    if((kind==ArchiveService||kind==RenameService||(kind==RecoveryService&&op!=0))&&semantic_running_){service_status(kind,"Wait for read-only classification before changing files");return;}
    if(kind==VideoService||kind==AudioService){
        auto* configuration=v.results->widget(0);
        auto* action=configuration?configuration->findChild<QPushButton*>("advancedServiceRun"):nullptr;
        if(!action){
            build_advanced_form(kind==VideoService?1:2,root);
            return;
        }
        auto* trust=configuration->findChild<QCheckBox*>("advancedTrustedInputs");
        if(trust&&!trust->isHidden()&&!trust->isChecked()){service_status(kind,"Confirm trusted PCM input");return;}
        const QPointer<QPushButton> guarded(action);
        service_workspace(kind,root,[guarded]{if(guarded)guarded->click();});
        return;
    }
    if(kind==CompareService){
        const auto a=service_source(root,v.source->text()),b=service_source(root,v.reference->text());
        if(a.isEmpty()||b.isEmpty()||a==b||!library_view_->analysis_matches(a,LibraryView::Mode::All,true)||
            !library_view_->analysis_matches(b,LibraryView::Mode::All,true)){service_status(kind,"Select two different files from the current Library collection");return;}
        const auto ak=LibraryDetails::media_kind(a),bk=LibraryDetails::media_kind(b);
        if((ak!="image"&&ak!="video")||ak!=bk){service_status(kind,"Choose two images or two videos");return;}
        const QFileInfo ai(a),bi(b);
        static_cast<void>(ai.size());static_cast<void>(bi.size());static_cast<void>(ai.lastModified());static_cast<void>(bi.lastModified());
        configure_default_runtime();
        const auto runtime=QCoreApplication::applicationFilePath(),bin=path(bin_);
        const auto decode=[](const QByteArray& raw)->QImage{
            const auto result=QJsonDocument::fromJson(raw).object();const int w=result.value("width").toInt(),h=result.value("height").toInt();
            const auto rgb=QByteArray::fromHex(result.value("rgb_hex").toString().toLatin1());
            if(w<1||h<1||w>512||h>512||rgb.size()!=w*h*3)return {};
            return QImage(reinterpret_cast<const uchar*>(rgb.constData()),w,h,w*3,QImage::Format_RGB888).copy();
        };
        service_start(kind,runtime,{"--library-thumbnail",a,ak,bin},[this,kind,a,b,ak,runtime,bin,ai,bi,decode](const QByteArray& raw){
            const auto first=decode(raw);if(first.isNull()){service_status(kind,"Invalid first preview");return;}
            service_start(kind,runtime,{"--library-thumbnail",b,ak,bin},[this,kind,a,b,ai,bi,first,decode](const QByteArray& next){
                const auto second=decode(next);const QFileInfo af(a),bf(b);
                if(second.isNull()||af.size()!=ai.size()||bf.size()!=bi.size()||af.lastModified()!=ai.lastModified()||bf.lastModified()!=bi.lastModified()){
                    service_status(kind,"Preview invalid or source changed");return;
                }
                auto& view=services_[kind];while(view.results->count()){auto* page=view.results->widget(0);view.results->removeTab(0);delete page;}
                auto* panel=new QWidget;auto* row=new QHBoxLayout(panel);
                for(const auto& entry:{std::pair{a,first},std::pair{b,second}}){
                    auto* col=new QVBoxLayout;auto* name=new QLabel(QFileInfo(entry.first).fileName());name->setTextFormat(Qt::PlainText);name->setWordWrap(true);col->addWidget(name);
                    auto* preview=new EvidenceCanvas;preview->set_image(entry.second);col->addWidget(preview,1);row->addLayout(col,1);
                }
                view.results->addTab(panel,"Side by side");view.summary->setText("Display previews · not duplicate authority");service_status(kind,"Preview comparison complete");
            });
        });
        return;
    }
    if(kind==ImageService){
        if(v.operation->currentText()!="Evidence heatmaps"){service_status(kind,"Select an image evidence operation");return;}
        const auto source=image_service_source(root,v.source->text());
        if(source.isEmpty()||!library_view_->analysis_matches(source,LibraryView::Mode::Images)){
            service_status(kind,"Choose a supported local image");return;
        }
        inspect_image_maps(source);return;
    }
    if(!anchor()){service_status(kind,"Valid independently retained transaction anchor required");return;}
    const auto anchorCount=count_->text(),anchorTip=tip_->text();
    if(kind==RenameService){
        const auto prefix=v.parameter->text().trimmed();const auto names=v.files->toPlainText().split('\n',Qt::SkipEmptyParts);
        if(prefix.isEmpty()||prefix.contains(QRegularExpression("[<>:\"/\\\\|?*]"))||names.isEmpty()||names.size()>64){
            service_status(kind,"Enter a safe prefix and 1–64 files");return;
        }
        QStringList files;for(const auto& name:names){const auto file=service_source(root,name);if(file.isEmpty()||files.contains(file)||QFileInfo(file).absolutePath()!=root){service_status(kind,"Files must be unique and in the selected directory");return;}files.append(file);}
        files.sort(Qt::CaseSensitive);QStringList pairs;QString message;int ordinal=0;
        for(const auto& file:files){auto name=prefix+QString("%1").arg(++ordinal,4,10,QChar('0'));const auto suffix=QFileInfo(file).suffix();if(!suffix.isEmpty())name+="."+suffix;pairs<<file<<name;message+=QFileInfo(file).fileName()+" → "+name+"\n";}
        service_workspace(kind,root,[this,kind,pairs,message,anchorCount,anchorTip]{
            const auto ws=path(workspace_),id=request_id();
            service_start(kind,exe("media_archive_review"),QStringList{"rename-preview",ws,id}+pairs,[this,kind,ws,id,pairs,message,anchorCount,anchorTip](const QByteArray& bytes){
                const auto approval=json(bytes).value("approval_sha256").toString();
                if(!analysis_review::digest(approval)){service_status(kind,"Invalid rename plan");return;}
                service_approve(kind,"Rename plan",message,[this,kind,ws,id,pairs,approval,anchorCount,anchorTip]{
                    if(count_->text()!=anchorCount||tip_->text()!=anchorTip||path(workspace_)!=ws){service_status(kind,"Transaction state changed; preview again");return;}
                    service_start(kind,exe("media_archive_review"),QStringList{"rename-apply",ws,id,approval,anchorCount,anchorTip}+pairs,[this,kind,id](const QByteArray& raw){
                        update_anchor(raw);invalidate_review();auto e=json(raw);e.insert("request_id",id);service_report(kind,e);
                    });
                });
            });
        });return;
    }
    if(kind==RecoveryService){
        const auto prior=v.parameter->text().trimmed();
        if(!QRegularExpression("^[0-9a-f]{32}$").match(prior).hasMatch()){service_status(kind,"Enter a valid request ID");return;}
        service_workspace(kind,root,[this,kind,op,prior,anchorCount,anchorTip]{
            const auto ws=path(workspace_),id=request_id();
            if(op==0){service_start(kind,exe("media_archive_review"),{"operation-status",ws,prior,anchorCount,anchorTip},[this,kind](const QByteArray& raw){
                const auto e=json(raw);if(e.isEmpty()){service_status(kind,"Invalid recovery evidence");return;}service_report(kind,e);
            });return;}
            const QString action=op==1?"undo":"rename-undo";
            service_start(kind,exe("media_archive_review"),{action+"-preview",ws,prior,id},[this,kind,action,ws,prior,id,anchorCount,anchorTip](const QByteArray& raw){
                const auto sha=json(raw).value("journal_sha256").toString();if(!analysis_review::digest(sha)){service_status(kind,"Invalid recovery journal");return;}
                service_approve(kind,"Restore original files","Request: "+prior+"\n"+QString::fromUtf8(raw),[this,kind,action,ws,prior,id,sha,anchorCount,anchorTip]{
                    if(count_->text()!=anchorCount||tip_->text()!=anchorTip||path(workspace_)!=ws){service_status(kind,"Transaction state changed; preview again");return;}
                    service_start(kind,exe("media_archive_review"),{action,ws,prior,id,sha,anchorCount,anchorTip},[this,kind,id](const QByteArray& bytes){update_anchor(bytes);invalidate_review();auto e=json(bytes);e.insert("request_id",id);service_report(kind,e);});
                });
            });
        });return;
    }
    if(kind==ArchiveService){
        const auto* item=groups_->currentItem();
        if(!item||!analysis_review::archive_category(item->text(0))||database_.isEmpty()||
            QFileInfo(review_root_).canonicalFilePath()!=QFileInfo(root).canonicalFilePath()){
            service_status(kind,"Select an exact or similar match in Review for this folder");return;
        }
        const auto src=service_source(root,item->data(0,Qt::UserRole).toString()),keep=service_source(root,item->data(1,Qt::UserRole).toString());
        if(src!=service_source(root,v.source->text())||keep!=service_source(root,v.reference->text())){service_status(kind,"Review selection changed; use Library selection again");return;}
        const auto sourceSha=item->data(2,Qt::UserRole).toString(),keeperSha=item->data(3,Qt::UserRole).toString();
        const QString mode=item->text(0)=="exact"?"exact":"visual-review";
        if(src.isEmpty()||keep.isEmpty()||src==keep||!analysis_review::digest(sourceSha)||!analysis_review::digest(keeperSha)){service_status(kind,"Invalid review selection");return;}
        service_workspace(kind,root,[this,kind,root,src,keep,sourceSha,keeperSha,mode,anchorCount,anchorTip]{
            if(quarantine_->text().trimmed().isEmpty()){service_status(kind,"Initialize the private source-volume quarantine in Settings");return;}
            const auto quarantine=QFileInfo(path(quarantine_)).canonicalFilePath(),ws=path(workspace_),id=request_id();
            if(quarantine.isEmpty()||LibraryView::within_root(root,quarantine)||LibraryView::within_root(quarantine,root)){
                service_status(kind,"A separate initialized quarantine is required");return;
            }
            const QStringList common{ws,src,keep,quarantine,id,mode};
            service_start(kind,exe("media_archive_review"),QStringList{"preview"}+common,[this,kind,common,src,keep,id,sourceSha,keeperSha,anchorCount,anchorTip](const QByteArray& raw){
                const auto e=json(raw);const auto approval=e.value("approval_sha256").toString();
                if(!analysis_review::digest(approval)||e.value("source_sha256").toString()!=sourceSha||e.value("keeper_sha256").toString()!=keeperSha){service_status(kind,"Review evidence changed; scan again");return;}
                service_approve(kind,"Reversible archive","Move candidate to private quarantine:\n"+src+"\n\nRetain:\n"+keep,[this,kind,common,id,approval,anchorCount,anchorTip]{
                    if(count_->text()!=anchorCount||tip_->text()!=anchorTip||path(workspace_)!=common.first()){service_status(kind,"Transaction state changed; preview again");return;}
                    service_start(kind,exe("media_archive_review"),QStringList{"apply"}+common+QStringList{approval,anchorCount,anchorTip},[this,kind,id](const QByteArray& bytes){
                        update_anchor(bytes);invalidate_review();auto result=json(bytes);result.insert("request_id",id);service_report(kind,result);
                    });
                });
            });
        });
    }
}
