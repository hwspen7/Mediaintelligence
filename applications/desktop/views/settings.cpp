#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"
#include <QClipboard>
#include <QSettings>

namespace {
QLabel* settings_label(const QString& title,const QString& name){
    auto* label=new QLabel(title);label->setTextFormat(Qt::PlainText);label->setObjectName(name);
    return label;
}
QVBoxLayout* settings_group(QVBoxLayout* page,const QString& title){
    if(!title.isEmpty())page->addWidget(settings_label(title,"settingsGroupTitle"));
    auto* frame=new QFrame;frame->setObjectName("settingsGroup");
    frame->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Maximum);
    auto* column=new QVBoxLayout(frame);column->setContentsMargins(12,3,12,3);column->setSpacing(0);
    page->addWidget(frame,0);return column;
}
QHBoxLayout* settings_row(QVBoxLayout* group,const QString& title,DesktopGlyph glyph){
    if(group->count()){
        auto* rule=new QFrame;rule->setObjectName("settingsRule");rule->setFixedHeight(1);group->addWidget(rule);
    }
    auto* row=new QWidget;row->setObjectName("settingsRow");
    row->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Maximum);
    auto* layout=new QHBoxLayout(row);layout->setContentsMargins(0,7,0,7);layout->setSpacing(9);
    auto* icon=new QLabel;icon->setPixmap(desktop_icon(glyph,QColor("#771719")).pixmap(18,18));icon->setFixedWidth(21);
    layout->addWidget(icon);
    auto* label=settings_label(title,"settingsRowLabel");label->setMinimumWidth(145);
    label->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Preferred);layout->addWidget(label);
    group->addWidget(row);return layout;
}
QPushButton* settings_button(QHBoxLayout* row,const QString& title,const QString& name={}){
    auto* button=new QPushButton(title);button->setObjectName(name);
    button->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Fixed);row->addWidget(button);return button;
}
}

void Window::build_settings(){
    auto* setup=create_page(QString(),"workspacePage",DesktopGlyph::Settings);
    setup->setContentsMargins(18,15,18,15);
    settings_pages_=new QStackedWidget;
    settings_pages_->setObjectName("settingsPages");
    setup->addWidget(settings_pages_,1);
    const auto section=[this](const QString& title,const QString& name,DesktopGlyph glyph){
        auto* page=new QWidget;page->setObjectName(name);
        auto* layout=new QVBoxLayout(page);layout->setContentsMargins(0,0,0,0);layout->setSpacing(11);
        auto* heading=new QHBoxLayout;heading->setContentsMargins(0,0,0,5);heading->setSpacing(10);
        auto* symbol=new QLabel;symbol->setPixmap(desktop_icon(glyph,QColor("#771719")).pixmap(25,25));heading->addWidget(symbol);
        heading->addWidget(settings_label(title,"settingsPageHeading"),1);layout->addLayout(heading,0);
        settings_pages_->addWidget(page);return layout;
    };
    const auto path_row=[this](QVBoxLayout* group,const QString& title,QLineEdit* edit,bool directory,DesktopGlyph glyph){
        auto* row=settings_row(group,title,glyph);
        edit->setPlaceholderText(directory?"Choose a folder":"Choose a file");
        edit->setMinimumWidth(0);row->addWidget(edit,1);
        auto* browse=settings_button(row,"Browse");
        connect(browse,&QPushButton::clicked,this,[this,edit,directory]{
            const auto selected=directory?QFileDialog::getExistingDirectory(this,"Select directory",edit->text()):
                QFileDialog::getOpenFileName(this,"Select file",edit->text());
            if(!selected.isEmpty())edit->setText(selected);
        });
        return row;
    };
    const auto action_row=[this](QVBoxLayout* group,const QString& label,const QString& action,
        DesktopGlyph glyph,const std::function<void()>& callback){
        auto* row=settings_row(group,label,glyph);row->addStretch();
        auto* button=settings_button(row,action);
        connect(button,&QPushButton::clicked,this,[callback]{callback();});
    };

    auto* privacy=section("Privacy & access","settingsPrivacyPage",DesktopGlyph::Settings);
    privacy->addWidget(settings_label("Approved folders","settingsGroupTitle"));
    privacy->addWidget(home_->create_access_panel(settings_pages_->widget(0)),0);
    privacy->addStretch(1);

    auto* locations=section("Storage locations","settingsLocationsPage",DesktopGlyph::Folder);
    auto* library=settings_group(locations,"Media library");
    library_->setObjectName("settingsLibrary");
    path_row(library,"Library folder",library_,true,DesktopGlyph::Folder);
    auto* workspace=settings_group(locations,"Private workspace");
    workspace_->setObjectName("settingsStorage");
    path_row(workspace,"Workspace folder",workspace_,true,DesktopGlyph::Archive);
    auto* init_row=settings_row(workspace,"Workspace initialization",DesktopGlyph::Settings);
    init_row->addStretch();auto* init=settings_button(init_row,"Initialize workspace","initializeWorkspace");
    auto* quarantine=settings_group(locations,"Private quarantine");
    path_row(quarantine,"Quarantine folder",quarantine_,true,DesktopGlyph::Archive);
    auto* quarantine_row=settings_row(quarantine,"Quarantine initialization",DesktopGlyph::Settings);
    quarantine_row->addStretch();auto* init_quarantine=settings_button(quarantine_row,"Initialize quarantine","initializeQuarantine");
    // These are the existing transaction-service command targets. Do not
    // substitute directory creation or claim security based on path existence.
    init->setToolTip("Initialize and validate a private workspace using the native engine.");
    init_quarantine->setToolTip("Initialize a protected quarantine using the native archive service.");
    locations->addStretch(1);

    auto* models=section("Model inference","settingsModelsPage",DesktopGlyph::Image);
    auto* model_group=settings_group(models,"ONNX model");
    path_row(model_group,"Model file",model_,false,DesktopGlyph::Image);
    auto* digest_row=settings_row(model_group,"Trusted SHA-256",DesktopGlyph::Files);
    sha_->setPlaceholderText("64-character trusted digest");sha_->setMinimumWidth(0);digest_row->addWidget(sha_,1);
    auto* dimension_row=settings_row(model_group,"Output dimensions",DesktopGlyph::Settings);
    model_dimensions_->addItems({"512","576","768","960"});model_dimensions_->setCurrentText("576");
    dimension_row->addStretch();model_dimensions_->setMinimumWidth(120);dimension_row->addWidget(model_dimensions_);
    auto* verify_row=settings_row(model_group,"Model identity",DesktopGlyph::Files);verify_row->addStretch();
    auto* verify=settings_button(verify_row,"Verify model","verifyModelIdentity");
    connect(verify,&QPushButton::clicked,this,[this]{verify_model_identity();});
    auto* retrieval=settings_group(models,QString());
    auto* disclosure=new QToolButton;disclosure->setObjectName("settingsAdvancedRetrieval");
    disclosure->setText("Advanced similarity options");disclosure->setCheckable(true);
    disclosure->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);disclosure->setArrowType(Qt::RightArrow);
    disclosure->setAutoRaise(true);retrieval->addWidget(disclosure);
    auto* expert=new QScrollArea;expert->setObjectName("settingsAdvancedSimilarityOptions");expert->setWidgetResizable(true);
    expert->setFrameShape(QFrame::NoFrame);expert->setMaximumHeight(210);expert->setMinimumHeight(56);
    expert->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    expert->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    auto* expertContent=new QWidget;auto* expertRows=new QVBoxLayout(expertContent);expertRows->setContentsMargins(0,0,0,0);expertRows->setSpacing(0);
    expert->setWidget(expertContent);retrieval->addWidget(expert);expert->hide();
    connect(disclosure,&QToolButton::toggled,expert,[disclosure,expert](bool open){expert->setVisible(open);disclosure->setArrowType(open?Qt::DownArrow:Qt::RightArrow);});
    auto* strategyRow=settings_row(expertRows,"Advanced search",DesktopGlyph::Scan);
    auto* strategy=new QComboBox;strategy->setObjectName("settingsAdvancedSearchStrategy");
    strategy->addItems({"Reference","Sparse"});strategyRow->addStretch();strategyRow->addWidget(strategy);
    auto* secondRow=settings_row(expertRows,"Secondary model",DesktopGlyph::Image);
    auto* secondEnabled=new QCheckBox("Enable");secondEnabled->setObjectName("settingsSecondaryEnabled");
    secondRow->addStretch();secondRow->addWidget(secondEnabled);
    auto* second=new QLineEdit;second->setObjectName("settingsSecondaryModel");
    path_row(expertRows,"Secondary ONNX",second,false,DesktopGlyph::Files);
    auto* secondHashRow=settings_row(expertRows,"Trusted SHA-256",DesktopGlyph::Files);
    auto* secondHash=new QLineEdit;secondHash->setObjectName("settingsSecondaryDigest");secondHash->setMinimumWidth(0);secondHashRow->addWidget(secondHash,1);
    auto* secondDimsRow=settings_row(expertRows,"Output dimensions",DesktopGlyph::Settings);
    auto* secondDims=new QComboBox;secondDims->setObjectName("settingsSecondaryDimensions");secondDims->addItems({"512","576","768","960"});secondDims->setCurrentText("576");
    secondDimsRow->addStretch();secondDimsRow->addWidget(secondDims);
    auto* precisionRow=settings_row(expertRows,"Trusted RGB precision",DesktopGlyph::Image);
    auto* precision=new QCheckBox("Enable");precision->setObjectName("settingsPrecisionEnabled");precisionRow->addStretch();precisionRow->addWidget(precision);
    precision->setToolTip("Enable only for a trusted RGB image corpus.");
    auto* precisionModeRow=settings_row(expertRows,"Precision search",DesktopGlyph::Scan);
    auto* precisionMode=new QComboBox;precisionMode->setObjectName("settingsPrecisionStrategy");precisionMode->addItems({"Reference","Sparse"});
    precisionModeRow->addStretch();precisionModeRow->addWidget(precisionMode);
    auto* prior=new QLineEdit;prior->setObjectName("settingsPrecisionPrior");path_row(expertRows,"Prior precision index",prior,false,DesktopGlyph::Files);
    auto* priorHashRow=settings_row(expertRows,"Index SHA-256",DesktopGlyph::Files);
    auto* priorHash=new QLineEdit;priorHash->setObjectName("settingsPrecisionPriorDigest");priorHash->setMinimumWidth(0);priorHashRow->addWidget(priorHash,1);
    auto* semantic=settings_group(models,"Semantic classification");
    auto* semantic_model=settings_row(semantic,"Classification model",DesktopGlyph::Image);
    semantic_model->addStretch();semantic_model->addWidget(settings_label("CLIP ViT-B/32","settingsSemanticModel"));
    auto* semantic_device=settings_row(semantic,"Inference device",DesktopGlyph::Settings);
    semantic_device->addStretch();auto* device=new QComboBox;device->setObjectName("settingsSemanticDevice");
    device->addItems({"Automatic (CUDA preferred)","CPU","CUDA"});
    QSettings preferences(QSettings::IniFormat,QSettings::UserScope,"MediaIntelligence","Desktop");
    const auto saved=preferences.value("semantic/device","Automatic (CUDA preferred)").toString();
    device->setCurrentIndex(qMax(0,device->findText(saved)));semantic_device->addWidget(device);
    connect(device,&QComboBox::currentTextChanged,this,[](const QString& value){
        QSettings config(QSettings::IniFormat,QSettings::UserScope,"MediaIntelligence","Desktop");
        config.setValue("semantic/device",value);
    });
    auto* semantic_status=settings_row(semantic,"Local model assets",DesktopGlyph::Files);
    auto* status=settings_label("Not checked","settingsSemanticStatus");status->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    semantic_status->addWidget(status,1);
    auto* prepare=settings_button(semantic_status,"Prepare","settingsSemanticPrepare");
    auto* check=settings_button(semantic_status,"Verify","settingsSemanticVerify");
    connect(prepare,&QPushButton::clicked,this,[this]{prepare_semantic_model();});
    connect(check,&QPushButton::clicked,this,&Window::verify_semantic_configuration);
    connect(settings_pages_,&QStackedWidget::currentChanged,this,[this](int index){if(index==2)update_semantic_settings();});
    update_semantic_settings();
    models->addStretch(1);

    auto* environment=section("Runtime & resources","settingsRuntimePage",DesktopGlyph::Settings);
    auto* paths=settings_group(environment,"Runtime");
    python_->setObjectName("settingsRuntime");
    path_row(paths,"Python executable",python_,false,DesktopGlyph::Files);
    path_row(paths,"Repository",repo_,true,DesktopGlyph::Folder);
    path_row(paths,"Release binaries",bin_,true,DesktopGlyph::Archive);
    auto* resources=settings_group(environment,"Engine resources");
    action_row(resources,"Worker and I/O limits","Configure",DesktopGlyph::Settings,[this]{inspect_engine_settings();});
    action_row(resources,"Installed image capabilities","View",DesktopGlyph::Image,[this]{inspect_format_capabilities();});
    auto* index_group=settings_group(environment,"Library index");
    auto* index_row=settings_row(index_group,"Native index",DesktopGlyph::Files);index_row->addStretch();
    auto* refresh_index=settings_button(index_row,"Refresh","settingsRefreshNativeIndex");
    auto* rebuild_index=settings_button(index_row,"Rebuild","settingsRebuildNativeIndex");
    connect(refresh_index,&QPushButton::clicked,this,[this]{refresh_native_index(false);});
    connect(rebuild_index,&QPushButton::clicked,this,[this]{refresh_native_index(true);});
    environment->addStretch(1);

    auto* history=section("Transaction history","settingsHistoryPage",DesktopGlyph::Recovery);
    auto* anchor_group=settings_group(history,"Independent history anchor");
    auto* count_row=settings_row(anchor_group,"Anchor count",DesktopGlyph::Files);
    count_->setObjectName("settingsHistory");count_row->addStretch();count_->setMaximumWidth(150);count_row->addWidget(count_);
    auto* tip_row=settings_row(anchor_group,"Anchor SHA-256",DesktopGlyph::Files);
    tip_->setMinimumWidth(0);tip_row->addWidget(tip_,1);
    auto* anchor_note=settings_label("Retain anchors independently. Never reset an existing anchor to bypass recovery.","settingsSafetyNote");
    anchor_note->setWordWrap(true);history->addWidget(anchor_note);
    history->addStretch(1);

    auto* diagnostics=section("Diagnostics","settingsDiagnosticsPage",DesktopGlyph::Settings);
    auto* tools=settings_group(diagnostics,QString());
    action_row(tools,"Storage properties","Inspect",DesktopGlyph::Archive,[this]{inspect_storage();});
    auto* log_heading=new QHBoxLayout;log_heading->addWidget(settings_label("Diagnostic log","settingsGroupTitle"),1);
    auto* copy=settings_button(log_heading,"Copy","openDiagnostics");
    connect(copy,&QPushButton::clicked,this,[this]{QApplication::clipboard()->setText(log_->toPlainText());});
    diagnostics->addLayout(log_heading);
    log_->setObjectName("activityLog");log_->setReadOnly(true);log_->setMaximumBlockCount(2000);
    log_->setMinimumHeight(80);diagnostics->addWidget(log_,1);
}

void Window::show_diagnostics(){
    if(!settings_pages_)return;
    pages_->setCurrentIndex(5);
    const int index=settings_pages_->count()-1;
    settings_pages_->setCurrentIndex(index);
    if(auto* navigation=findChild<QListWidget*>("folderNavigation"))navigation->setCurrentRow(index);
}

void Window::field(QFormLayout* form,const QString& title,QLineEdit* edit,bool directory){
        auto* row=new QWidget;auto* layout=new QHBoxLayout(row);
        layout->setContentsMargins(0,0,0,0);layout->addWidget(edit);
        auto* browse=new QPushButton("Browse");layout->addWidget(browse);
        connect(browse,&QPushButton::clicked,this,[this,edit,directory]{
            const auto selected=directory?QFileDialog::getExistingDirectory(this,"Select directory",edit->text()):
                QFileDialog::getOpenFileName(this,"Select file",edit->text());
            if(!selected.isEmpty())edit->setText(selected);
        });
        form->addRow(title,row);
    }

bool Window::review_runtime()const{
        for(auto* e:{python_,repo_,workspace_,library_})if(e->text().trimmed().isEmpty())return false;
        return QFileInfo(path(python_)).isFile()&&QFileInfo(path(repo_)).isDir()&&
            QFileInfo(exe("media_cli")).isFile()&&QFileInfo(path(workspace_)).isDir()&&QFileInfo(path(library_)).isDir();
    }

bool Window::config()const{
        return review_runtime()&&!model_->text().trimmed().isEmpty()&&QFileInfo(path(model_)).isFile()&&
            analysis_review::digest(sha_->text());
    }


void Window::inspect_engine_settings(){
    if(process_.state()!=QProcess::NotRunning||workspace_->text().trimmed().isEmpty())return;
    const auto workspace=path(workspace_);
    start(exe("media_cli"),{"workspace-settings",workspace},[this,workspace](const QByteArray& raw){
        const auto match=QRegularExpression(
            "^Generation: ([0-9]+)\\r?\\nWorkers: ([0-9]+)\\r?\\nGlobal I/O: ([0-9]+)\\r?\\nPer-volume I/O: ([0-9]+)\\r?\\nDatabase pages: ([0-9]+)\\s*$")
            .match(QString::fromUtf8(raw));
        if(!match.hasMatch()){append("Invalid engine settings evidence");return;}
        QDialog dialog(this);dialog.setWindowTitle("Engine resource settings");
        auto* form=new QFormLayout(&dialog);
        form->addRow("Generation",new QLabel(match.captured(1)));
        QList<QLineEdit*> inputs;
        const QStringList labels{"Workers","Global I/O","Per-volume I/O","Database pages"};
        for(int i=0;i<labels.size();++i){
            auto* edit=new QLineEdit(match.captured(i+2));inputs<<edit;form->addRow(labels[i],edit);
        }
        auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        form->addRow(buttons);
        connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        connect(buttons,&QDialogButtonBox::accepted,&dialog,[&]{
            for(int i=0;i<inputs.size();++i){
                bool ok=false;const auto value=inputs[i]->text().toULongLong(&ok);
                if(!ok||!value||(i<3&&value>64)){
                    QMessageBox::warning(&dialog,"Engine settings","Enter valid positive resource limits.");return;
                }
            }
            dialog.accept();
        });
        if(dialog.exec()!=QDialog::Accepted)return;
        QStringList args{"workspace-settings-set",workspace,match.captured(1)};
        for(auto* input:inputs)args<<input->text();
        start(exe("media_cli"),args,[this](const QByteArray& result){
            QMessageBox::information(this,"Engine resource settings",QString::fromUtf8(result).trimmed());
        });
    });
}

void Window::inspect_storage(){
    if(process_.state()!=QProcess::NotRunning)return;
    const auto root=QFileDialog::getExistingDirectory(this,"Inspect storage",path(library_));
    if(root.isEmpty())return;
    start(exe("media_cli"),{"storage-probe",root},[this,root](const QByteArray& raw){
        auto report=json(raw);
        if(!report.value("capacity_bytes").isDouble()||!report.value("available_bytes").isDouble()||
            !report.value("topology_complete").isBool()||!report.value("disks").isArray()){
            append("Invalid storage evidence");return;
        }
        report.insert("directory",root);report.insert("review_only",true);report.insert("mutation_authorized",false);
        analysis_review::show(this,"Storage properties",report);
    });
}

void Window::inspect_format_capabilities(){
    if(process_.state()!=QProcess::NotRunning)return;
    start(exe("media_cli"),{"image-capabilities-json"},[this](const QByteArray& raw){
        QJsonArray formats;QStringList seen;
        for(const auto& line:raw.split('\n')){
            if(line.trimmed().isEmpty())continue;
            const auto row=json(line);const auto extension=row.value("extension").toString();
            if(!extension.startsWith('.')||seen.contains(extension)||!row.value("format").isString()||
                !row.value("normal_route").isString()||!row.value("sequence_backend_implemented").isBool()){
                append("Invalid image capability evidence");return;
            }
            seen<<extension;formats.append(row);
        }
        if(formats.size()!=LibraryView::patterns(LibraryView::Mode::Images).size()){
            append("Image capability inventory does not match the media registry");return;
        }
        analysis_review::show(this,"Installed image capabilities",QJsonObject{{"formats",formats},
            {"review_only",true},{"mutation_authorized",false}});
    });
}

void Window::verify_model_identity(){
    if(process_.state()!=QProcess::NotRunning||model_->text().trimmed().isEmpty())return;
    const auto model=path(model_);
    const QFileInfo before(model);
    if(!before.isFile()||before.isSymLink()||before.size()<=0||before.size()>128ll*1024*1024){
        QMessageBox::warning(this,"Model identity","Select a bounded local ONNX model.");return;
    }
    const auto actual=evidence_hash(model,128ll*1024*1024);
    const QFileInfo after(model);
    if(!analysis_review::digest(actual)||before.size()!=after.size()||before.lastModified()!=after.lastModified()){
        append("Model changed or could not be read");return;
    }
    const auto expected=sha_->text().trimmed();
    if(!expected.isEmpty()&&expected!=actual){
        QMessageBox::warning(this,"Model identity","The configured trusted digest does not match. No configuration was changed.");return;
    }
    if(expected.isEmpty()){
        if(QMessageBox::question(this,"Approve local model",
            "Verify this model against your independent trusted source before approving its SHA-256:\n"+actual,
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        sha_->setText(actual);
    }
    analysis_review::show(this,"Model identity",QJsonObject{{"path",model},{"sha256",actual},
        {"bytes",before.size()},{"configured_dimensions",model_dimensions_->currentText()},
        {"digest_verified",true},{"inference_accuracy_verified",false}});
}
