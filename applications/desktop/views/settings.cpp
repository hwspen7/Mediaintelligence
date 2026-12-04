#include "../shell/main_window.hpp"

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

bool Window::config()const{
        for(auto* e:{python_,repo_,bin_,workspace_,library_,model_})if(e->text().trimmed().isEmpty())return false;
        return QFileInfo(path(python_)).isFile()&&QFileInfo(path(model_)).isFile()&&
            QFileInfo(path(repo_)).isDir()&&QFileInfo(path(bin_)).isDir()&&QFileInfo(path(library_)).isDir()&&
            QRegularExpression("^[0-9a-f]{64}$").match(sha_->text()).hasMatch();
    }

