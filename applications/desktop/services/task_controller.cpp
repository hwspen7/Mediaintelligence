#include "../shell/main_window.hpp"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

void Window::release_scan_job(){
#ifdef Q_OS_WIN
    if(scan_job_){CloseHandle(static_cast<HANDLE>(scan_job_));scan_job_=nullptr;}
#endif
}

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
        output_.clear();output_overflow_=false;completed_=std::move(done);failed_=std::move(failed);
        task_error_.clear();task_stderr_line_.clear();task_progress_done_=-1;task_progress_total_=-1;
        task_stage_=scan_active_?(scan_kind_==0?"Finding exact duplicates":scan_kind_==1?"Finding similar media":
            scan_kind_==2?"Reading media":"Preparing classification"):"Running";
        if(scan_active_&&!args.isEmpty()&&args.first().startsWith("workspace-"))task_stage_="Preparing workspace";
        if(!scan_active_&&!service_active_)panel_->setEnabled(false);
        if(scan_active_&&stdout_file.endsWith(".partial"))scan_partial_file_=stdout_file;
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
void Window::read_task_diagnostics(const QByteArray& bytes){
    task_stderr_line_+=bytes;
    if(task_stderr_line_.size()>128*1024)task_stderr_line_=task_stderr_line_.right(128*1024);
    const QByteArray prefix("MI_SCAN_PROGRESS ");
    for(;;){
        const auto end=task_stderr_line_.indexOf('\n');
        if(end<0)break;
        const auto line=task_stderr_line_.left(end).trimmed();task_stderr_line_.remove(0,end+1);
        if(line.isEmpty())continue;
        if(line.startsWith(prefix)){
            const auto progress=json(line.mid(prefix.size()));
            const auto stage=progress.value("stage").toString();
            const auto done=progress.value("done").toInteger(-1);
            const auto total=progress.value("total").toInteger(-1);
            if(scan_active_&&!stage.isEmpty()&&stage.size()<=64&&done>=0&&done<=2000000&&
                total<=2000000&&(total<0||done<=total)){
                task_stage_=stage;task_progress_done_=done;task_progress_total_=total;
                continue;
            }
        }
        const auto diagnostic=QString::fromUtf8(line);
        append(diagnostic);task_error_=(task_error_+diagnostic+'\n').right(2048);
    }
}

void Window::bind_tasks(){
        connect(&process_,&QProcess::stateChanged,this,[this](QProcess::ProcessState){refresh_scan_controls();refresh_service_controls();});
        connect(&process_,&QProcess::started,this,[this]{
            if(!scan_active_)return;
            if(scan_cancel_requested_){process_.kill();return;}
#ifdef Q_OS_WIN
            const HANDLE job=CreateJobObjectW(nullptr,nullptr);
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            const HANDLE child=OpenProcess(PROCESS_SET_QUOTA|PROCESS_TERMINATE,FALSE,static_cast<DWORD>(process_.processId()));
            const bool assigned=job&&child&&SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,static_cast<DWORD>(sizeof(limits)))&&AssignProcessToJobObject(job,child);
            if(child)CloseHandle(child);
            if(!assigned){
                if(job)CloseHandle(job);
                task_error_="Unable to contain the scan process tree";
                process_.kill();return;
            }
            scan_job_=job;
#endif
        });
        connect(&task_timer_,&QTimer::timeout,this,[this]{
            QString state=QString("%1 · %2 s").arg(task_stage_).arg(task_clock_.elapsed()/1000);
            if(scan_active_&&task_progress_done_>=0){
                state+=QString(" · %1").arg(QLocale().toString(task_progress_done_));
                if(task_progress_total_>=0)state+=QString(" / %1").arg(QLocale().toString(task_progress_total_));
            }
            task_state_->setText(state);
            if(scan_active_&&scan_status_&&!scan_cancel_requested_){
                scan_status_->setText(state);
                if(scan_progress_&&task_progress_total_>0){
                    scan_progress_->setRange(0,static_cast<int>(task_progress_total_));
                    scan_progress_->setValue(static_cast<int>(task_progress_done_));
                }
                if((scan_kind_==1||scan_kind_==2)&&task_progress_done_>=0&&scan_metrics_&&scan_metrics_->count()>0&&
                    (task_stage_=="Discovering media"||task_stage_=="Reading media"||task_stage_=="Finding candidates")){
                    if(auto* frame=scan_metrics_->itemAt(0)->widget())
                        if(auto* value=frame->findChild<QLabel*>("scanMetricValue"))
                            value->setText(QLocale().toString(task_progress_done_));
                }
            }
            if(service_active_&&service_owner_>=0)service_status(service_owner_,state);
        });
        connect(&process_,&QProcess::readyReadStandardOutput,this,[this]{
            const auto bytes=process_.readAllStandardOutput();
            if(output_.size()+bytes.size()>16*1024*1024){output_overflow_=true;process_.kill();return;}
            output_+=bytes;
        });
        connect(&process_,&QProcess::readyReadStandardError,this,[this]{
            read_task_diagnostics(process_.readAllStandardError());
        });
        connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            append(process_.errorString());
            if(error==QProcess::FailedToStart){completed_={};auto failure=std::move(failed_);failed_={};panel_->setEnabled(true);task_timer_.stop();task_state_->hide();if(failure&&!scan_cancel_requested_)failure(process_.errorString());else if(!scan_active_)show_diagnostics();if(scan_active_)finish_scan("Failed to start");}
        });
        connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
            const auto tail=process_.readAllStandardOutput();
            if(output_.size()+tail.size()>16*1024*1024)output_overflow_=true;else output_+=tail;
            read_task_diagnostics(process_.readAllStandardError()+"\n");
            release_scan_job();
            task_timer_.stop();task_state_->hide();
            panel_->setEnabled(true);auto done=std::move(completed_);completed_={};auto failure=std::move(failed_);failed_={};
            if(scan_cancel_requested_){if(scan_active_)finish_scan("Cancelled");return;}
            if(code!=0||status!=QProcess::NormalExit||output_overflow_){
                append("Task failed or output limit exceeded; no automatic replay. Exit "+QString::number(code));
                if(failure)failure(task_error_.trimmed().isEmpty()?QString("Analysis failed (exit %1)").arg(code):task_error_.trimmed());
                else if(!scan_active_)show_diagnostics();
                if(scan_active_){
                    const auto lines=task_error_.trimmed().split('\n',Qt::SkipEmptyParts);
                    finish_scan(lines.isEmpty()?QString("Scan failed"):lines.last().trimmed().left(300));
                }
                return;
            }
            append(QString::fromUtf8(output_.left(8192)));
            const QByteArray result=output_;
            if(done)done(result);
            else if(!scan_active_)show_diagnostics();
            if(scan_active_&&!scan_worker_&&process_.state()==QProcess::NotRunning)finish_scan("Incomplete scan");
        });
}

