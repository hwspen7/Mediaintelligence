#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"

void Window::build_settings(){
        auto* setup=create_page("Settings","workspacePage",DesktopGlyph::Settings);
        auto* setup_scroll=new QScrollArea;
        setup_scroll->setObjectName("settingsScroll");
        setup_scroll->setWidgetResizable(true);
        setup_scroll->setFrameShape(QFrame::NoFrame);
        auto* setup_content=new QWidget;
        setup_content->setObjectName("settingsContent");
        auto* setup_layout=new QVBoxLayout(setup_content);
        setup_layout->setContentsMargins(0,0,10,0);
        setup_layout->setSpacing(14);
        const auto make_form=[&](const QString& title){
            auto* section_layout=create_surface(setup_layout,title);
            auto* form=new QFormLayout;
            form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            form->setRowWrapPolicy(QFormLayout::WrapLongRows);
            form->setHorizontalSpacing(16);
            form->setVerticalSpacing(10);
            section_layout->addLayout(form);
            return form;
        };
        library_->setObjectName("settingsLibrary");
        workspace_->setObjectName("settingsStorage");
        python_->setObjectName("settingsRuntime");
        count_->setObjectName("settingsHistory");
        auto* privacy=make_form("Privacy & Access");
        auto* access=new QPushButton("Quick Scan permissions");access->setObjectName("settingsPrivacy");
        connect(access,&QPushButton::clicked,this,[this]{home_->configure();});
        privacy->addRow(access);
        auto* revoke=new QPushButton("Revoke access and clear results");
        connect(revoke,&QPushButton::clicked,this,[this]{home_->revoke();});privacy->addRow(revoke);
        auto* assets=make_form("Library and analysis");
        field(assets,"Media library",library_,true);
        field(assets,"Primary ONNX model",model_,false);
        assets->addRow("Trusted model SHA-256",sha_);
        model_dimensions_->addItems({"512","576","768","960"});model_dimensions_->setCurrentText("576");
        assets->addRow("Model output dimensions",model_dimensions_);
        auto* storage=make_form("Private storage");
        field(storage,"Private workspace",workspace_,true);
        field(storage,"Private quarantine",quarantine_,true);
        auto* storage_actions=new QHBoxLayout;
        auto* init=new QPushButton("Initialize workspace");
        init->setObjectName("initializeWorkspace");
        auto* init_quarantine=new QPushButton("Initialize quarantine");
        init_quarantine->setObjectName("initializeQuarantine");
        storage_actions->addWidget(init);
        storage_actions->addWidget(init_quarantine);
        storage_actions->addStretch();
        storage->addRow(storage_actions);
        auto* environment=make_form("Runtime environment");
        field(environment,"Python executable",python_,false);
        field(environment,"Repository",repo_,true);
        field(environment,"Release binaries",bin_,true);
        auto* anchors=make_form("Transaction history anchors");
        anchors->addRow("History anchor count",count_);
        anchors->addRow("History anchor tip",tip_);
        auto* anchor_note=new QLabel("Retain transaction history anchors independently. Never reset an existing anchor to bypass recovery.");
        anchor_note->setWordWrap(true);
        anchors->addRow(anchor_note);
        setup_layout->addStretch();
        setup_scroll->setWidget(setup_content);
        setup->addWidget(setup_scroll,1);
        auto* diagnostics=new QDialog(this);
        diagnostics_=diagnostics;
        diagnostics->setObjectName("diagnosticsDialog");
        diagnostics->setWindowTitle("Diagnostics");
        diagnostics->resize(850,520);
        auto* diagnostics_layout=new QVBoxLayout(diagnostics);
        log_->setObjectName("activityLog");
        log_->setReadOnly(true);
        log_->setMaximumBlockCount(2000);
        diagnostics_layout->addWidget(log_,1);
        auto* close_details=new QDialogButtonBox(QDialogButtonBox::Close);
        diagnostics_layout->addWidget(close_details);
        connect(close_details,&QDialogButtonBox::rejected,diagnostics,&QDialog::hide);
        auto* details=new QPushButton("Diagnostics");
        details->setObjectName("openDiagnostics");
        connect(details,&QPushButton::clicked,this,[diagnostics]{diagnostics->show();diagnostics->raise();diagnostics->activateWindow();});
        auto* diagnostics_section=create_surface(setup_layout,"Support");
        diagnostics_section->addWidget(details,0,Qt::AlignLeft);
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
