#include "../shell/main_window.hpp"
#include "../analysis_review.hpp"

bool Window::anchor()const{
        bool ok{};static_cast<void>(count_->text().toULongLong(&ok));
        return ok&&QRegularExpression("^[0-9a-f]{64}$").match(tip_->text()).hasMatch();
    }

void Window::update_anchor(const QByteArray& bytes){
        const auto receipt_result=json(bytes);
        if(!receipt_result.value("enrolled").toBool()||!receipt_result.contains("anchor_count")||!receipt_result.contains("anchor_tip")){
            append("Receipt enrollment not confirmed. Reconcile before retry.");return;
        }
        count_->setText(QString::number(receipt_result.value("anchor_count").toInteger()));
        tip_->setText(receipt_result.value("anchor_tip").toString());
        append("Retain anchor independently: "+count_->text()+" "+tip_->text());
    }

void Window::bind_transaction_actions(){
        connect(required_control("initializeWorkspace"),&QPushButton::clicked,this,[this]{
            if(block_semantic_mutation())return;
            if(workspace_->text().trimmed().isEmpty()||!QFileInfo(exe("media_cli")).isFile())return;
            start(exe("media_cli"),{"workspace-init",path(workspace_)},{});
        });
        connect(required_control("initializeQuarantine"),&QPushButton::clicked,this,[this]{
            if(block_semantic_mutation())return;
            if(quarantine_->text().trimmed().isEmpty()||!QFileInfo(exe("media_archive_review")).isFile())return;
            start(exe("media_archive_review"),{"init",path(quarantine_)},{});
        });
        connect(required_control("recoveryStatus"),&QPushButton::clicked,this,[this]{
            if(!anchor())return;
            bool ok{};const auto id=QInputDialog::getText(this,"Recovery status","Request ID",QLineEdit::Normal,{},&ok);
            if(!ok||!QRegularExpression("^[0-9a-f]{32}$").match(id).hasMatch())return;
            start(exe("media_archive_review"),{"operation-status",path(workspace_),id,count_->text(),tip_->text()},{});
        });
        connect(required_control("crossVolumePlan"),&QPushButton::clicked,this,[this]{
            if(!review_runtime()||quarantine_->text().trimmed().isEmpty())return;
            const auto src=QFileDialog::getOpenFileName(this,"Original source file",path(library_));
            if(src.isEmpty())return;
            const auto dest=QFileDialog::getSaveFileName(this,"Destination file in initialized private target directory");
            if(dest.isEmpty()||QFileInfo::exists(dest))return;
            const auto proposal=QFileDialog::getSaveFileName(this,"New cross-volume plan",{},"JSON (*.json)");
            if(proposal.isEmpty()||QFileInfo::exists(proposal))return;
            start(path(python_),{QDir(path(repo_)).filePath("infrastructure/system_services/cross_volume_archive.py"),"--archive",exe("media_archive_review"),
                "plan","--workspace",path(workspace_),"--source",src,"--destination",dest,"--quarantine",path(quarantine_),
                "--output",proposal},[this,proposal](const QByteArray& b){append("Cross-volume plan: "+proposal+" "+QString::fromUtf8(b));});
        });
        connect(required_control("crossVolumeOperation"),&QPushButton::clicked,this,[this]{
            if(block_semantic_mutation())return;
            if(!review_runtime()||!anchor())return;
            const auto proposal=QFileDialog::getOpenFileName(this,"Open cross-volume plan",{},"JSON (*.json)");
            if(proposal.isEmpty())return;
            QFile plan_file(proposal);
            if(!plan_file.open(QIODevice::ReadOnly)||plan_file.size()>1024*1024)return;
            const auto raw=plan_file.readAll();plan_file.close();
            const auto plan_result=json(raw);
            if(plan_result.value("schema").toInt()!=1||plan_result.value("mutation_authorized").toBool(true)||
                QFileInfo(plan_result.value("workspace").toString()).canonicalFilePath()!=QFileInfo(path(workspace_)).canonicalFilePath())return;
            const auto sha=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());
            bool ok{};
            const auto stage=QInputDialog::getItem(this,"Cross-volume operation","Choose separate step",
                {"status","copy","relocate"},0,false,&ok);
            if(!ok)return;
            const QStringList prefix{QDir(path(repo_)).filePath("infrastructure/system_services/cross_volume_archive.py"),"--archive",exe("media_archive_review")};
            const QStringList common{"--plan",proposal,"--plan-sha256",sha};
            const QStringList anchors{"--anchor-count",count_->text(),"--anchor-tip",tip_->text()};
            if(stage=="status"){start(path(python_),prefix+QStringList{"status"}+common+anchors,{});return;}
            const auto receipt=proposal+"."+stage+".receipt.json";
            if(QFileInfo::exists(receipt)){append("Existing intent; inspect status before proceeding.");return;}
            const auto message="Source: "+plan_result.value("source").toString()+"\nDestination: "+plan_result.value("destination").toString()+
                "\nQuarantine: "+plan_result.value("quarantine").toString()+"\nPlan SHA-256: "+sha;
            if(stage=="copy"){
                if(QMessageBox::question(this,"Approve verified copy",message+"\nCopy only; retain original.",
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                start(path(python_),prefix+QStringList{"copy"}+common+anchors+QStringList{"--receipt",receipt},
                    [this](const QByteArray& r){update_anchor(r);invalidate_review();});
                return;
            }
            start(path(python_),prefix+QStringList{"relocate-preview"}+common,
                [this,prefix,common,anchors,receipt,message](const QByteArray& b){
                    const auto approval=json(b).value("approval_sha256").toString();
                    if(approval.size()!=64)return;
                    if(QMessageBox::question(this,"Approve source quarantine",message+"\nVerified copy exists. Move original to reversible source-volume quarantine.\nApproval: "+approval,
                        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                    start(path(python_),prefix+QStringList{"relocate"}+common+anchors+
                        QStringList{"--receipt",receipt,"--approval-sha256",approval},
                        [this](const QByteArray& r){update_anchor(r);invalidate_review();});
                    invalidate_review();
                });
        });
        connect(required_control("archiveExactGroup"),&QPushButton::clicked,this,[this]{
            if(block_semantic_mutation())return;
            const auto* item=groups_->currentItem();
            if(!item||item->text(0)!="exact"||database_.isEmpty()||!review_runtime()||!anchor()||
                quarantine_->text().trimmed().isEmpty()||
                QFileInfo(path(library_)).canonicalFilePath()!=QFileInfo(review_root_).canonicalFilePath())return;
            const auto plan_path=QFileDialog::getSaveFileName(this,"New exact archive proposal",{},"JSON (*.json)");
            if(plan_path.isEmpty()||QFileInfo::exists(plan_path))return;
            const auto script=QDir(path(repo_)).filePath("intelligence/library_intelligence/archive_review_plan.py");
            const QStringList command{script,"--archive",exe("media_archive_review")};
            start(path(python_),command+QStringList{"preview","--database",database_,"--workspace",path(workspace_),
                "--quarantine",path(quarantine_),"--output",plan_path,"--category","exact","--group",item->text(1)},
                [this,command,plan_path](const QByteArray& b){
                    const auto sha=json(b).value("plan_sha256").toString();
                    QFile plan_file(plan_path);
                    if(sha.size()!=64||!plan_file.open(QIODevice::ReadOnly)||plan_file.size()>8*1024*1024)return;
                    const auto raw=plan_file.readAll();plan_file.close();
                    if(QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())!=sha)return;
                    const auto batch_result=json(raw);
                    const auto entries=batch_result.value("entries").toArray();
                    if(batch_result.value("category").toString()!="exact"||entries.isEmpty()||entries.size()>1000)return;
                    QDialog dialog(this);dialog.setWindowTitle("Select exact duplicates for reversible archive");dialog.resize(950,500);
                    auto* layout=new QVBoxLayout(&dialog);auto* tree=new QTreeWidget;
                    tree->setHeaderLabels({"Archive candidate","Keeper"});layout->addWidget(tree);
                    for(const auto& value:entries){
                        const auto entry=value.toObject();
                        auto* row=new QTreeWidgetItem(tree,QStringList{entry.value("source").toString(),entry.value("keeper").toString()});
                        row->setData(0,Qt::UserRole,entry.value("id").toString());row->setCheckState(0,Qt::Unchecked);
                    }
                    auto* note=new QLabel("Select each file explicitly. No permanent deletion. Plan digest: "+sha);note->setWordWrap(true);layout->addWidget(note);
                    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);layout->addWidget(buttons);
                    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
                    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
                    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
                    if(dialog.exec()!=QDialog::Accepted)return;
                    QStringList selected;
                    for(int i=0;i<tree->topLevelItemCount();++i){
                        const auto* row=tree->topLevelItem(i);
                        if(row->checkState(0)==Qt::Checked)selected<<"--approve-id"<<row->data(0,Qt::UserRole).toString();
                    }
                    if(selected.isEmpty())return;
                    const auto progress=plan_path+".progress.jsonl";
                    if(QFileInfo::exists(progress))return;
                    start(path(python_),command+QStringList{"apply","--plan",plan_path,"--approve-plan-sha256",sha,
                        "--anchor-count",count_->text(),"--anchor-tip",tip_->text(),"--progress",progress}+selected,
                        [this,progress](const QByteArray& r){
                            const auto response=json(r);
                            if(response.value("complete").toBool()){
                                count_->setText(QString::number(response.value("anchor_count").toInteger()));
                                tip_->setText(response.value("anchor_tip").toString());
                                append("Retain updated anchor independently; progress log: "+progress);
                            }
                            invalidate_review();
                        });
                    // Even a partial failure may have mutated a selected file.
                    invalidate_review();
                });
        });
        connect(required_control("batchRename"),&QPushButton::clicked,this,[this]{
            if(block_semantic_mutation())return;
            if(!anchor()||workspace_->text().trimmed().isEmpty())return;
            auto files=QFileDialog::getOpenFileNames(this,"Select 1 to 64 files in one directory",path(library_));
            if(files.isEmpty()||files.size()>64)return;
            files.sort(Qt::CaseSensitive);
            bool ok{};
            const auto prefix=QInputDialog::getText(this,"Rename prefix","Prefix (number and original extension appended)",
                QLineEdit::Normal,"media_",&ok);
            if(!ok||prefix.isEmpty())return;
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower();
            const auto ws=path(workspace_);
            QStringList pairs;QString message;
            int ordinal=0;
            for(const auto& source:files){
                const auto suffix=QFileInfo(source).suffix();
                auto filename=prefix+QString("%1").arg(++ordinal,4,10,QChar('0'));
                if(!suffix.isEmpty())filename+="."+suffix;
                pairs<<source<<filename;message+=source+" → "+filename+"\n";
            }
            start(exe("media_archive_review"),QStringList{"rename-preview",ws,id}+pairs,
                [this,ws,id,pairs,message](const QByteArray& b){
                    const auto sha=json(b).value("approval_sha256").toString();
                    if(sha.size()!=64)return;
                    QDialog dialog(this);dialog.setWindowTitle("Explicit rename approval");
                    auto* layout=new QVBoxLayout(&dialog);
                    auto* plan=new QPlainTextEdit;plan->setReadOnly(true);plan->setPlainText(message);layout->addWidget(plan);
                    auto* label=new QLabel("Plan SHA-256: "+sha+"\nRequest ID: "+id);label->setWordWrap(true);layout->addWidget(label);
                    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);layout->addWidget(buttons);
                    buttons->button(QDialogButtonBox::Ok)->setText("Approve rename");
                    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
                    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
                    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
                    if(dialog.exec()!=QDialog::Accepted)return;
                    start(exe("media_archive_review"),QStringList{"rename-apply",ws,id,sha,count_->text(),tip_->text()}+pairs,
                        [this,id](const QByteArray& r){update_anchor(r);append("Rename request ID: "+id);invalidate_review();});
                });
        });
        connect(required_control("undoRename"),&QPushButton::clicked,this,[this]{
            if(block_semantic_mutation())return;
            if(!anchor())return;
            bool ok{};const auto prior=QInputDialog::getText(this,"Undo batch rename","Completed rename request ID",QLineEdit::Normal,{},&ok);
            if(!ok||!QRegularExpression("^[0-9a-f]{32}$").match(prior).hasMatch())return;
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower(),ws=path(workspace_);
            start(exe("media_archive_review"),{"rename-undo-preview",ws,prior,id},[this,ws,prior,id](const QByteArray& b){
                const auto sha=json(b).value("journal_sha256").toString();
                if(sha.size()!=64||QMessageBox::question(this,"Approve rename undo","Restore original filenames using verified journal?",
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                start(exe("media_archive_review"),{"rename-undo",ws,prior,id,sha,count_->text(),tip_->text()},
                    [this](const QByteArray& r){update_anchor(r);invalidate_review();});
            });
        });
        connect(required_control("archiveSelected"),&QPushButton::clicked,this,[this]{
            if(block_semantic_mutation())return;
            auto* item=groups_->currentItem();
            if(!item||(item->text(0)!="exact"&&item->text(0)!="near")||!anchor()||quarantine_->text().trimmed().isEmpty()||
                QFileInfo(path(library_)).canonicalFilePath()!=QFileInfo(review_root_).canonicalFilePath())return;
            const auto src=item->data(0,Qt::UserRole).toString(),keep=item->data(1,Qt::UserRole).toString();
            const auto source_sha=item->data(2,Qt::UserRole).toString(),keeper_sha=item->data(3,Qt::UserRole).toString();
            const auto mode=item->text(0)=="exact"?QString("exact"):QString("visual-review");
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower();
            const QStringList common{path(workspace_),src,keep,path(quarantine_),id,mode};
            start(exe("media_archive_review"),QStringList{"preview"}+common,
                [this,common,id,src,keep,mode,source_sha,keeper_sha](const QByteArray& b){
                    const auto approval_result=json(b);const auto approval=approval_result.value("approval_sha256").toString();
                    if(approval.size()!=64||approval_result.value("source_sha256").toString()!=source_sha||
                        approval_result.value("keeper_sha256").toString()!=keeper_sha){append("Review evidence stale. Rescan before approval.");return;}
                    const auto message="Move to private quarantine (reversible).\nCandidate: "+src+"\nKeeper: "+keep+
                        "\nMode: "+mode+"\nApproval: "+approval+"\nRequest ID: "+id+
                        "\nConfirm only after reviewing both files. No permanent deletion.";
                    if(QMessageBox::question(this,"Explicit archive approval",message,QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                    start(exe("media_archive_review"),QStringList{"apply"}+common+QStringList{approval,count_->text(),tip_->text()},
                        [this,id](const QByteArray& r){update_anchor(r);append("Archive request ID: "+id);invalidate_review();});
                });
        });
        connect(required_control("undoArchive"),&QPushButton::clicked,this,[this]{
            if(block_semantic_mutation())return;
            if(!anchor())return;
            bool ok{};const auto prior=QInputDialog::getText(this,"Undo","Completed archive request ID",QLineEdit::Normal,{},&ok);
            if(!ok||!QRegularExpression("^[0-9a-f]{32}$").match(prior).hasMatch())return;
            const auto id=QUuid::createUuid().toString(QUuid::Id128).toLower();
            const auto ws=path(workspace_);
            start(exe("media_archive_review"),{"undo-preview",ws,prior,id},[this,ws,prior,id](const QByteArray& b){
                const auto sha=json(b).value("journal_sha256").toString();if(sha.size()!=64)return;
                if(QMessageBox::question(this,"Approve undo","Restore archived source using verified journal "+sha+"?",
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
                start(exe("media_archive_review"),{"undo",ws,prior,id,sha,count_->text(),tip_->text()},
                    [this](const QByteArray& r){update_anchor(r);invalidate_review();});
            });
        });
}


void Window::reconcile_history(bool enroll){
    if(block_semantic_mutation())return;
    if(process_.state()!=QProcess::NotRunning||!anchor()||workspace_->text().trimmed().isEmpty())return;
    bool ok=false;
    const auto id=QInputDialog::getText(this,"Transaction history","Authenticated request ID",QLineEdit::Normal,{},&ok);
    if(!ok||!QRegularExpression("^[0-9a-f]{32}$").match(id).hasMatch())return;
    const auto ws=path(workspace_),count=count_->text(),tip=tip_->text();
    const QStringList common{ws,id,count,tip};
    const auto apply=[this,enroll,common,count,tip,id](const QString& approval){
        if(count_->text()!=count||tip_->text()!=tip){append("History anchor changed; retry review.");return;}
        const auto explanation=enroll?"Enroll the verified completed receipt":"Reconcile the authenticated history tail";
        if(QMessageBox::question(this,"Explicit history approval",QString(explanation)+" for request "+id+
            "? This changes the history anchor, not media files.",QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        auto args=QStringList{enroll?"enroll-pending":"reconcile-tail"}+common;
        if(enroll)args<<approval;
        start(exe("media_archive_review"),args,[this,count,tip](const QByteArray& raw){
            const auto e=json(raw);const auto next=e.value("anchor_count").toInteger(-1);
            const auto digest=e.value("anchor_tip").toString();
            bool count_ok=false;const auto previous=count.toULongLong(&count_ok);
            if(!count_ok||next<0||static_cast<qulonglong>(next)<previous||!analysis_review::digest(digest)||
                !e.value("mutation_authorized").isBool()||e.value("mutation_authorized").toBool()||
                count_->text()!=count||tip_->text()!=tip){
                append("History reconciliation evidence invalid; retain the original anchor.");return;
            }
            count_->setText(QString::number(next));tip_->setText(digest);
            append("Retain reconciled anchor independently: "+count_->text()+" "+digest);
            invalidate_review();analysis_review::show(this,"History reconciliation",e);
        });
    };
    if(enroll){
        start(exe("media_archive_review"),QStringList{"enroll-preview"}+common,[this,apply](const QByteArray& raw){
            const auto e=json(raw);const auto digest=e.value("approval_sha256").toString();
            if(!analysis_review::digest(digest)||e.value("mutation_authorized").toBool(true)){
                append("Pending receipt approval invalid");return;
            }
            apply(digest);
        });
    }else{
        start(exe("media_archive_review"),QStringList{"operation-status"}+common,[this,apply](const QByteArray& raw){
            const auto e=json(raw);
            if(!e.value("requires_review").isBool()||e.value("mutation_authorized").toBool(true)){
                append("Invalid recovery status");return;
            }
            analysis_review::show(this,"Recovery status",e);apply({});
        });
    }
}
