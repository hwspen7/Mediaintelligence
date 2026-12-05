#pragma once
#include <QProcess>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QThread>
#include <QSet>
#include <QHash>
#include <functional>
#include <memory>
#include <vector>

namespace dashboard_scheduler_qt {
struct Job{QStringList command;QString volume;int weight{1};};
using Wave=std::vector<std::size_t>;
using Plan=std::vector<Wave>;
class Scheduler{
    QProcess planner_;
    bool disabled_{},used_go_{};
    QByteArray pending_;
    static constexpr qsizetype output_limit=8*1024*1024;
    static constexpr qsizetype protocol_limit=65536;
    void shutdown(){
        if(planner_.state()!=QProcess::NotRunning){planner_.kill();planner_.waitForFinished(1000);}
        disabled_=true;pending_.clear();
    }
    static Plan fallback(std::size_t count){
        Plan result;for(std::size_t i=0;i<count;++i)result.push_back({i});return result;
    }
    Plan plan(const std::vector<Job>& jobs,const QString& bin,int slots,int budget,const std::function<bool()>& live){
        if(jobs.empty())return {};
        if(disabled_||!live())return fallback(jobs.size());
        if(planner_.state()==QProcess::NotRunning){
            const auto path=QDir(bin).absoluteFilePath("media_dashboard_scheduler.exe");
            const QFileInfo info(path);
            if(!info.isFile()||info.isSymLink()){disabled_=true;return fallback(jobs.size());}
            planner_.start(path,QStringList{});
            if(!planner_.waitForStarted(1000)){shutdown();return fallback(jobs.size());}
        }
        QJsonArray descriptors;
        for(std::size_t i=0;i<jobs.size();++i)descriptors.append(QJsonObject{{"id",static_cast<int>(i)},{"volume",jobs[i].volume},{"weight",jobs[i].weight}});
        const auto request=QJsonDocument(QJsonObject{{"schema",1},{"slots",slots},{"budget",budget},{"jobs",descriptors}}).toJson(QJsonDocument::Compact)+"\n";
        if(request.size()>protocol_limit||planner_.write(request)!=request.size()){shutdown();return fallback(jobs.size());}
        QElapsedTimer deadline;deadline.start();
        while(!pending_.contains('\n')&&live()&&deadline.elapsed()<2000&&planner_.state()!=QProcess::NotRunning){
            planner_.waitForReadyRead(30);pending_+=planner_.readAllStandardOutput();planner_.readAllStandardError();
            if(pending_.size()>protocol_limit){shutdown();return fallback(jobs.size());}
        }
        const auto end=pending_.indexOf('\n');
        if(end<0){shutdown();return fallback(jobs.size());}
        const auto reply=QJsonDocument::fromJson(pending_.left(end)).object();pending_.remove(0,end+1);
        Plan result;QSet<int> seen;
        bool valid=reply.value("schema").toInt()==1&&!reply.contains("error")&&reply.value("waves").isArray();
        for(const auto& value:reply.value("waves").toArray()){
            if(!value.isArray()){valid=false;break;}
            const auto ids=value.toArray();if(ids.isEmpty()||ids.size()>slots){valid=false;break;}
            Wave wave;int weight=0;QHash<QString,int> volumes;
            for(const auto& id_value:ids){
                const int id=id_value.toInt(-1);
                if(id<0||static_cast<std::size_t>(id)>=jobs.size()||seen.contains(id)){valid=false;break;}
                const auto& job=jobs[static_cast<std::size_t>(id)];
                weight+=job.weight;if(weight>budget||++volumes[job.volume]>2){valid=false;break;}
                seen.insert(id);wave.push_back(static_cast<std::size_t>(id));
            }
            if(!valid)break;result.push_back(std::move(wave));
        }
        if(!valid||static_cast<std::size_t>(seen.size())!=jobs.size()){shutdown();return fallback(jobs.size());}
        used_go_=true;return result;
    }
public:
    ~Scheduler(){shutdown();}
    bool accelerated()const{return used_go_&&!disabled_;}
    std::vector<QByteArray> execute(const std::vector<Job>& jobs,const QString& bin,const std::function<bool()>& live){
        std::vector<QByteArray> results(jobs.size());
        if(jobs.empty()||jobs.size()>64)return results;
        const int slots=qBound(1,QThread::idealThreadCount()/2,4),budget=4;
        const auto waves=plan(jobs,bin,slots,budget,live);
        struct Active{std::size_t id{};std::unique_ptr<QProcess> process;QByteArray output;QElapsedTimer timer;bool failed{};};
        for(const auto& wave:waves){
            if(!live())break;
            std::vector<Active> active;active.reserve(wave.size());
            for(const auto id:wave){
                if(!live())break;
                const auto& job=jobs[id];if(job.command.size()!=7)continue;
                Active task;task.id=id;task.process=std::make_unique<QProcess>();task.timer.start();
                task.process->start(job.command.first(),job.command.mid(1));
                active.push_back(std::move(task));
            }
            while(!active.empty()){
                const bool permitted=live();
                for(auto it=active.begin();it!=active.end();){
                    auto& task=*it;auto& process=*task.process;
                    if(process.state()!=QProcess::NotRunning)process.waitForFinished(15);
                    auto part=process.readAllStandardOutput();process.readAllStandardError();
                    if(part.size()>output_limit-task.output.size())task.failed=true;else task.output+=part;
                    if(!permitted||task.timer.elapsed()>240000)task.failed=true;
                    if(task.failed&&process.state()!=QProcess::NotRunning){process.kill();process.waitForFinished(1000);}
                    if(process.state()==QProcess::NotRunning){
                        if(permitted&&!task.failed&&process.error()!=QProcess::FailedToStart&&process.exitStatus()==QProcess::NormalExit&&process.exitCode()==0)results[task.id]=std::move(task.output);
                        it=active.erase(it);
                    }else ++it;
                }
            }
        }
        if(!live())for(auto& result:results)result.clear();
        return results;
    }
};
}
