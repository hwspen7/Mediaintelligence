#include "../shell/main_window.hpp"

QString Window::path(QLineEdit* e){return QDir::cleanPath(e->text().trimmed());}

QString Window::exe(const QString& name)const{return QDir(path(bin_)).filePath(name+".exe");}

void Window::append(const QString& value){log_->appendPlainText(value);}

void Window::start(const QString& program,const QStringList& args,std::function<void(const QByteArray&)> done){
        if(process_.state()!=QProcess::NotRunning)return;
        output_.clear();output_overflow_=false;completed_=std::move(done);panel_->setEnabled(false);
        append("Running "+program);
        task_clock_.restart();task_state_->setText("Working...");task_state_->show();task_timer_.start(1000);
        process_.setProgram(program);process_.setArguments(args);process_.start();
    }

QJsonObject Window::json(const QByteArray& bytes){
        QJsonParseError error{};const auto doc=QJsonDocument::fromJson(bytes,&error);
        if(error.error!=QJsonParseError::NoError||!doc.isObject())return {};
        return doc.object();
    }

void Window::bind_tasks(){
        connect(&task_timer_,&QTimer::timeout,this,[this]{task_state_->setText(QString("Running: %1 s").arg(task_clock_.elapsed()/1000));});
        connect(&process_,&QProcess::readyReadStandardOutput,this,[this]{
            const auto bytes=process_.readAllStandardOutput();
            if(output_.size()+bytes.size()>16*1024*1024){output_overflow_=true;process_.kill();return;}
            output_+=bytes;
        });
        connect(&process_,&QProcess::readyReadStandardError,this,[this]{
            append(QString::fromUtf8(process_.readAllStandardError()));
        });
        connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            append(process_.errorString());
            if(error==QProcess::FailedToStart){completed_={};panel_->setEnabled(true);task_timer_.stop();task_state_->hide();if(diagnostics_)diagnostics_->show();}
        });
        connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
            output_+=process_.readAllStandardOutput();
            task_timer_.stop();task_state_->hide();
            panel_->setEnabled(true);auto done=std::move(completed_);completed_={};
            if(code!=0||status!=QProcess::NormalExit||output_overflow_){
                append("Task failed or output limit exceeded; no automatic replay. Exit "+QString::number(code));
                if(diagnostics_)diagnostics_->show();return;
            }
            append(QString::fromUtf8(output_.left(8192)));
            if(done)done(output_);
            else if(diagnostics_)diagnostics_->show();
        });
}

