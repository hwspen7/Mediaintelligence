#pragma once
#include "media_discovery_policy.hpp"
#include <QAbstractTableModel>
#include <QFileInfo>
#include <QDir>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QThread>
#include <QTimer>
#include <QIcon>
#include <QApplication>
#include <QStyle>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <functional>
#include <filesystem>
#include <utility>

class LibraryCatalog final:public QAbstractTableModel{
    struct State{
        std::mutex mutex;
        std::condition_variable space;
        QList<QFileInfo> pending;
        std::atomic_bool cancel{false},done{false},limited{false};
    };
    std::shared_ptr<State> state_;
    QList<QFileInfo> rows_;
    QHash<QString,int> paths_;
    QTimer poll_;
    QStringList roots_;
    QIcon icon_;
    static QString key(const QString& path){
        const auto cleaned=QDir::cleanPath(QDir::fromNativeSeparators(path));
#ifdef Q_OS_WIN
        return cleaned.toCaseFolded();
#else
        return cleaned;
#endif
    }
public:
    static constexpr int sortRole=Qt::UserRole+31;
    explicit LibraryCatalog(QObject* parent):QAbstractTableModel(parent),icon_(QApplication::style()->standardIcon(QStyle::SP_FileIcon)){
        poll_.setInterval(40);
        connect(&poll_,&QTimer::timeout,this,[this]{drain();});
    }
    ~LibraryCatalog()override{stop();}
    void stop(){
        poll_.stop();
        if(state_){state_->cancel=true;state_->space.notify_all();state_.reset();}
    }
    bool running()const{return state_&&(!state_->done||poll_.isActive());}
    bool limited()const{return state_&&state_->limited;}
    const QStringList& roots()const{return roots_;}
    int rowCount(const QModelIndex& parent={})const override{return parent.isValid()?0:static_cast<int>(rows_.size());}
    int columnCount(const QModelIndex& parent={})const override{return parent.isValid()?0:4;}
    QFileInfo fileInfo(const QModelIndex& index)const{
        return index.isValid()&&index.model()==this&&index.row()>=0&&index.row()<rows_.size()?rows_.at(index.row()):QFileInfo{};
    }
    QModelIndex pathIndex(const QString& path)const{
        const auto it=paths_.constFind(key(path));return it==paths_.cend()?QModelIndex{}:index(it.value(),0);
    }
    QVariant headerData(int section,Qt::Orientation orientation,int role)const override{
        if(orientation==Qt::Horizontal&&role==Qt::DisplayRole&&section>=0&&section<4)return QStringList{"Name","Size","Type","Date modified"}.at(section);
        return QAbstractTableModel::headerData(section,orientation,role);
    }
    QVariant data(const QModelIndex& index,int role)const override{
        if(!index.isValid()||index.row()<0||index.row()>=rows_.size())return {};
        const auto& f=rows_.at(index.row());
        if(role==Qt::ToolTipRole)return QDir::toNativeSeparators(f.absoluteFilePath());
        if(role==Qt::DecorationRole&&index.column()==0)return icon_;
        if(role!=Qt::DisplayRole&&role!=sortRole)return {};
        switch(index.column()){
            case 0:return f.fileName();
            case 1:if(role==sortRole)return f.size();return QString::number(static_cast<double>(f.size())/1024.0,'f',1)+" KiB";
            case 2:return f.suffix().toUpper();
            case 3:if(role==sortRole)return f.lastModified();return f.lastModified().toString("yyyy-MM-dd HH:mm");
            default:return {};
        }
    }
    void start(QStringList roots,std::function<bool(const QString&)> accepts,bool refresh=false){
        roots.removeDuplicates();roots.sort(Qt::CaseInsensitive);
        if(roots==roots_&&state_&&!refresh)return;
        stop();beginResetModel();rows_.clear();paths_.clear();roots_=std::move(roots);endResetModel();
        auto state=std::make_shared<State>();state_=state;
        if(roots_.isEmpty()){state->done=true;return;}
        auto* worker=QThread::create([state,roots=roots_,accepts=std::move(accepts)]{
            namespace fs=std::filesystem;
            constexpr qsizetype maxRows=2000000;
            qsizetype found=0;
            QList<QFileInfo> batch;batch.reserve(256);auto lastPublish=std::chrono::steady_clock::now();
            const auto publish=[&]{
                if(batch.isEmpty())return;
                std::unique_lock lock(state->mutex);
                state->space.wait(lock,[&]{return state->cancel||state->pending.size()<2048;});
                if(!state->cancel)state->pending.append(batch);
                batch.clear();lastPublish=std::chrono::steady_clock::now();
            };
            const auto visit=[&](auto&& self,const fs::path& path,int depth)->void{
                if(state->cancel||state->limited)return;
                if(depth>128){state->limited=true;return;}
                std::error_code error;
                fs::directory_iterator it(path,fs::directory_options::skip_permission_denied,error),end;
                while(!state->cancel&&!state->limited&&!error&&it!=end){
#ifdef Q_OS_WIN
                    QFileInfo f(QString::fromStdWString(it->path().native()));
#else
                    QFileInfo f(QString::fromStdString(it->path().native()));
#endif
                    if(!media_discovery_policy::excluded_entry(f)){
                        if(f.isDir()){
                            if(media_discovery_policy::excluded_directory(f.fileName())||media_discovery_policy::repository_directory(f.absoluteFilePath())){it.increment(error);continue;}
#ifdef Q_OS_WIN
                            if(!f.isJunction()&&f.isReadable())self(self,it->path(),depth+1);
#else
                            if(f.isReadable())self(self,it->path(),depth+1);
#endif
                        }else if(f.isFile()&&accepts(f.fileName())){
                            if(found>=maxRows){state->limited=true;break;}
                            f.stat();batch.append(f);++found;
                            if(batch.size()>=256||std::chrono::steady_clock::now()-lastPublish>=std::chrono::milliseconds(100))publish();
                        }
                    }
                    if(!batch.isEmpty()&&std::chrono::steady_clock::now()-lastPublish>=std::chrono::milliseconds(100))publish();
                    it.increment(error);
                }
            };
            for(const auto& root:roots){
                if(state->cancel||state->limited)break;
#ifdef Q_OS_WIN
                visit(visit,fs::path(root.toStdWString()),0);
#else
                visit(visit,fs::path(root.toStdString()),0);
#endif
            }
            publish();state->done=true;
        });
        connect(worker,&QThread::finished,worker,&QObject::deleteLater);
        worker->start();poll_.start();
    }
private:
    void drain(){
        const auto state=state_;if(!state)return;
        QList<QFileInfo> batch;
        {std::lock_guard lock(state->mutex);batch.swap(state->pending);}
        state->space.notify_all();
        QList<QFileInfo> unique;unique.reserve(batch.size());
        for(const auto& file:batch){
            const auto path=key(file.absoluteFilePath());
            if(paths_.contains(path))continue;
            paths_.insert(path,static_cast<int>(rows_.size()+unique.size()));unique.append(file);
        }
        if(!unique.isEmpty()){const int first=static_cast<int>(rows_.size());beginInsertRows({},first,first+static_cast<int>(unique.size())-1);rows_.append(unique);endInsertRows();}
        if(state->done){
            std::lock_guard lock(state->mutex);
            if(state->pending.isEmpty())poll_.stop();
        }
    }
};
