#include "../shell/main_window.hpp"

QString Window::path(QLineEdit* e){return QDir::cleanPath(e->text().trimmed());}

QString Window::exe(const QString& name)const{
    const auto directory=bin_->text().trimmed().isEmpty()?QCoreApplication::applicationDirPath():path(bin_);
    return QDir(directory).filePath(name+".exe");
}

void Window::append(const QString& value){log_->appendPlainText(value);}

void Window::start(const QString& program,const QStringList& args,std::function<void(const QByteArray&)> done,std::function<void(const QString&)> failed,const QString& stdout_file){
        if(process_.state()!=QProcess::NotRunning)return;
        // The independent classifier owns its read-only source snapshot.
        // Source-changing operations are guarded at their entry points and again here.
        if(semantic_running_){
            const auto name=QFileInfo(program).completeBaseName();
            const auto script=args.isEmpty()?QString():QFileInfo(args.first()).fileName();
            if((name=="media_archive_review"&&args.value(0)!="operation-status")||
                (script=="cross_volume_archive.py"&&args.value(3)!="plan"&&args.value(3)!="status")||script=="archive_review_plan.py"||
                (name=="media_cli"&&!args.isEmpty()&&(args.first()=="workspace-rebuild"||args.first()=="workspace-init"||args.first()=="workspace-settings-set"))){
                const QString message="Operation unavailable while semantic classification is running.";
                append(message);if(failed)failed(message);return;
            }
        }
        output_.clear();output_overflow_=false;completed_=std::move(done);failed_=std::move(failed);task_error_.clear();if(!scan_active_&&!service_active_)panel_->setEnabled(false);
        append("Running "+program);
        if(scan_active_&&scan_status_)scan_status_->setText("Running");
        task_clock_.restart();task_state_->setText("Working...");task_state_->show();task_timer_.start(1000);
        process_.setStandardOutputFile(stdout_file,QIODevice::Truncate);
        QStringList arguments=args;
        if(QFileInfo(program).fileName().startsWith("python",Qt::CaseInsensitive))arguments.prepend("-B");
        process_.setProgram(program);process_.setArguments(arguments);process_.start();
    }

QJsonObject Window::json(const QByteArray& bytes){
        QJsonParseError error{};const auto doc=QJsonDocument::fromJson(bytes,&error);
        if(error.error!=QJsonParseError::NoError||!doc.isObject())return {};
        return doc.object();
    }

void Window::bind_tasks(){
        connect(&process_,&QProcess::stateChanged,this,[this](QProcess::ProcessState){refresh_scan_controls();refresh_service_controls();});
        connect(&task_timer_,&QTimer::timeout,this,[this]{const auto state=QString("Running: %1 s").arg(task_clock_.elapsed()/1000);task_state_->setText(state);if(scan_active_&&scan_status_)scan_status_->setText(state);if(service_active_&&service_owner_>=0)service_status(service_owner_,state);});
        connect(&process_,&QProcess::readyReadStandardOutput,this,[this]{
            const auto bytes=process_.readAllStandardOutput();
            if(output_.size()+bytes.size()>16*1024*1024){output_overflow_=true;process_.kill();return;}
            output_+=bytes;
        });
        connect(&process_,&QProcess::readyReadStandardError,this,[this]{
            const auto error=QString::fromUtf8(process_.readAllStandardError());
            append(error);task_error_=(task_error_+error).right(2048);
        });
        connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            append(process_.errorString());
            if(error==QProcess::FailedToStart){completed_={};auto failure=std::move(failed_);failed_={};panel_->setEnabled(true);task_timer_.stop();task_state_->hide();if(failure)failure(process_.errorString());else if(!scan_active_)show_diagnostics();if(scan_active_)finish_scan("Failed to start");}
        });
        connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
            const auto tail=process_.readAllStandardOutput();
            if(output_.size()+tail.size()>16*1024*1024)output_overflow_=true;else output_+=tail;
            const auto error_tail=QString::fromUtf8(process_.readAllStandardError());
            if(!error_tail.isEmpty()){append(error_tail);task_error_=(task_error_+error_tail).right(2048);}
            task_timer_.stop();task_state_->hide();
            panel_->setEnabled(true);auto done=std::move(completed_);completed_={};auto failure=std::move(failed_);failed_={};
            if(code!=0||status!=QProcess::NormalExit||output_overflow_){
                append("Task failed or output limit exceeded; no automatic replay. Exit "+QString::number(code));
                if(failure)failure(task_error_.trimmed().isEmpty()?QString("Analysis failed (exit %1)").arg(code):task_error_.trimmed());
                else if(!scan_active_)show_diagnostics();
                if(scan_active_)finish_scan(task_error_.trimmed().isEmpty()?QString("Scan failed"):task_error_.trimmed().left(300));return;
            }
            append(QString::fromUtf8(output_.left(8192)));
            const QByteArray result=output_;
            if(done)done(result);
            else if(!scan_active_)show_diagnostics();
            if(scan_active_&&!scan_worker_&&process_.state()==QProcess::NotRunning)finish_scan("Incomplete scan");
        });
}

