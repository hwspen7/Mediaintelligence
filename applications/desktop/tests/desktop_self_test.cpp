#include "../shell/main_window.hpp"
#include "../shell/window_frame.hpp"
#include "../components/ribbon_button.hpp"
#include <QEnterEvent>
#include <QEventLoop>

#include <cstdio>

bool Window::self_test(){
    const auto fail=[](int line,const char* check){
        std::fprintf(stderr,"Desktop self-test failed at %s:%d (%s)\n",__FILE__,line,check);
        std::fflush(stderr);
        qCritical("Desktop self-test failed at line %d (%s)",line,check);
        const auto report=qEnvironmentVariable("MEDIA_DESKTOP_TEST_REPORT");
        if(!report.isEmpty()){
            QFile file(report);
            if(file.open(QIODevice::WriteOnly|QIODevice::Truncate)){
                file.write(QString("FAIL %1:%2 (%3)\n").arg(QString::fromUtf8(__FILE__)).arg(line).arg(QString::fromUtf8(check)).toUtf8());
            }
        }
        return false;
    };
        if(!desktop_frame::rounded_state(Qt::WindowNoState)||
            desktop_frame::rounded_state(Qt::WindowMaximized)||
            desktop_frame::rounded_state(Qt::WindowFullScreen))return fail(__LINE__,"window corner state policy");
        for(const QSize& dimensions:{QSize(1000,650),QSize(1280,760),QSize(1920,1080)}){
            const auto shape=desktop_frame::rounded_region(dimensions);
            const int right=dimensions.width()-1,bottom=dimensions.height()-1;
            if(shape.isEmpty()||shape.contains(QPoint(0,0))||shape.contains(QPoint(right,0))||
                shape.contains(QPoint(0,bottom))||shape.contains(QPoint(right,bottom))||
                !shape.contains(QPoint(dimensions.width()/2,0))||
                !shape.contains(QPoint(0,dimensions.height()/2))||
                !shape.contains(QPoint(dimensions.width()/2,dimensions.height()/2)))
                return fail(__LINE__,"rounded window fallback geometry");
        }
        auto* pages=findChild<QStackedWidget*>("desktopPages");
        if(!pages||pages->count()!=6||pages->currentIndex()!=0||findChild<QListWidget*>("desktopNavigation")||findChild<QWidget*>("rail"))return fail(__LINE__, "single sidebar startup");
        const QStringList page_names{"overviewPage","duplicateReviewPage","imageAnalysisPage","audioAnalysisPage","fileOperationsPage","workspacePage"};
        const QList<QStringList> action_names{
            {"chooseLibrary","openSettings","startDashboardReview","openDashboardReview","overviewArchive"},
            {"scanLibrary","openReview","comparePreviews","selectedQuality","keeperRecommendations","archiveSelected","archiveExactGroup"},
            {"imageHeatmaps"},
            {"scanAudioLibrary","openAudioEvidence","audioQuality"},
            {"batchRename","undoRename","undoArchive","recoveryStatus","crossVolumePlan","crossVolumeOperation"},
            {"initializeWorkspace","initializeQuarantine","openDiagnostics"}
        };
        for(int i=0;i<page_names.size();++i){
            pages->setCurrentIndex(i);
            auto* current=pages->currentWidget();
            if(!current||pages->currentIndex()!=i||current->objectName()!=page_names[i])return fail(__LINE__, "page identity");
            for(const auto& name:action_names[i])
                if(!current->findChild<QPushButton*>(name))return fail(__LINE__, "required page control");
        }
#ifdef MEDIA_AUDIO_PLAYBACK
        if(!pages->widget(3)->findChild<QPushButton*>("audioAudition"))return fail(__LINE__, "optional audio audition control");
#endif
        auto* diagnostics=findChild<QDialog*>("diagnosticsDialog");
        auto* queue=findChild<QListWidget*>("overviewQueue");
        auto* folders=findChild<QListWidget*>("folderNavigation");
        if(!pages->widget(1)->isAncestorOf(groups_)||!log_->isReadOnly()||panel_->isAncestorOf(log_)||
            !diagnostics||!diagnostics->isAncestorOf(log_)||diagnostics->isVisible()||
            !task_state_->isHidden()||findChild<QStatusBar*>()||!queue||!folders||!folders->isVisible()||
            folders->count()!=5||findChildren<QListWidget*>("folderNavigation").size()!=1||
            !(windowFlags()&Qt::FramelessWindowHint)||!findChild<QFrame*>("appHeader")||
            !findChild<QToolButton*>("windowMinimize")||!findChild<QToolButton*>("windowMaximize")||
            !findChild<QToolButton*>("windowClose")||findChild<QLineEdit*>("overviewSearch")||
            !findChild<QToolButton*>("commandCompare"))return fail(__LINE__, "desktop shell invariants");
        auto* ribbon=findChild<QFrame*>("commandRibbon");
        if(!ribbon||findChild<QFrame*>("menuRow"))return fail(__LINE__, "single ribbon");
        const QStringList command_names{"Library","Scan","Review","Compare","Image","Video","Audio","Archive","Rename","Recovery","Settings"};
        QList<QToolButton*> commands;
        if(!ribbon->layout())return fail(__LINE__,"ribbon layout");
        for(int index=0;index<ribbon->layout()->count();++index){
            auto* item=ribbon->layout()->itemAt(index);
            if(item){if(auto* command=qobject_cast<QToolButton*>(item->widget()))commands.push_back(command);}
        }
        if(commands.size()!=command_names.size()||ribbon->findChildren<QFrame*>("ribbonDivider",Qt::FindDirectChildrenOnly).size()!=3)return fail(__LINE__, "ribbon command and divider counts");
        for(int i=0;i<command_names.size();++i){
            auto* button=commands[i];
            if(button->text()!=command_names[i]||button->icon().isNull()||button->iconSize()!=QSize(26,26))return fail(__LINE__, "ribbon label and icon");
            if(!dynamic_cast<RibbonButton*>(button)||button->size()!=QSize(80,66)||button->focusPolicy()!=Qt::StrongFocus)return fail(__LINE__,"rounded ribbon component");
            if(i!=3&&i!=8&&(!button->menu()||button->menu()->actions().isEmpty()||button->popupMode()!=QToolButton::InstantPopup))return fail(__LINE__, "ribbon popup contents");
            if((i==3||i==8)&&button->menu())return fail(__LINE__,"direct command behavior");
        }
        auto* hover_button=dynamic_cast<RibbonButton*>(commands.first());
        const auto settle_hover=[]{
            QEventLoop loop;
            QTimer::singleShot(210,&loop,&QEventLoop::quit);
            loop.exec();
        };
        QEnterEvent hover_enter(QPointF(12,12),QPointF(12,12),QPointF(12,12));
        QApplication::sendEvent(hover_button,&hover_enter);
        settle_hover();
        if(hover_button->hover_progress()<0.99)return fail(__LINE__,"ribbon hover transition");
        QEvent hover_leave(QEvent::Leave);
        QApplication::sendEvent(hover_button,&hover_leave);
        settle_hover();
        if(hover_button->hover_progress()>0.01)return fail(__LINE__,"ribbon hover reset");
        hover_button->setEnabled(false);
        QApplication::sendEvent(hover_button,&hover_enter);
        if(hover_button->hover_progress()!=0.0)return fail(__LINE__,"disabled ribbon hover");
        hover_button->setEnabled(true);
        QApplication::sendEvent(hover_button,&hover_leave);
        auto* archive_selected_action=findChild<QAction*>("commandArchiveSelected");
        auto* archive_exact_action=findChild<QAction*>("commandArchiveExact");
        auto* video_compare_action=findChild<QAction*>("commandVideoCompare");
        auto* keeper_advice_action=findChild<QAction*>("commandKeeperAdvice");
        auto* compare_button=findChild<QToolButton*>("commandCompare");
        if(!archive_selected_action||!archive_exact_action||!video_compare_action||!keeper_advice_action||
            compare_button->isEnabled()||archive_selected_action->isEnabled()||
            archive_exact_action->isEnabled()||video_compare_action->isEnabled()||keeper_advice_action->isEnabled())return fail(__LINE__, "empty review action states");
        findChild<QToolButton*>("commandReview")->menu()->actions().first()->trigger();
        if(pages->currentIndex()!=1)return fail(__LINE__, "review navigation");
        findChild<QToolButton*>("commandImage")->menu()->actions().first()->trigger();
        if(pages->currentIndex()!=2)return fail(__LINE__, "image navigation");
        findChild<QToolButton*>("commandSettings")->menu()->actions().first()->trigger();
        if(pages->currentIndex()!=5)return fail(__LINE__, "settings navigation");
        pages->setCurrentIndex(0);
        if(!pages->widget(0)->findChild<QPushButton*>("startDashboardReview")||
            !pages->widget(0)->findChild<QPushButton*>("openDashboardReview")||!dashboard_chart_)return fail(__LINE__, "dashboard controls");
        pages->widget(0)->findChild<QPushButton*>("openSettings")->click();
        if(pages->currentIndex()!=5)return fail(__LINE__, "dashboard settings navigation");
        const auto* sidebar_title=findChild<QLabel*>("folderTitle");
        if(!sidebar_title||sidebar_title->text()!="Settings"||folders->count()!=5)return fail(__LINE__,"settings sidebar");
        pages->setCurrentIndex(2);
        if(sidebar_title->text()!="Image"||folders->count()!=1||folders->item(0)->text()!="Evidence heatmaps")return fail(__LINE__,"image sidebar");
        pages->setCurrentIndex(0);
        if(sidebar_title->text()!="Library"||folders->count()!=3)return fail(__LINE__,"library sidebar");
        folders->setCurrentRow(1);
        if(pages->currentIndex()!=0||overview_filter_->currentIndex()!=1)return fail(__LINE__,"exact sidebar filter");
        overview_filter_->setCurrentIndex(2);
        if(folders->currentRow()!=2)return fail(__LINE__,"reverse sidebar filter synchronization");
        folders->setCurrentRow(0);
        if(overview_filter_->currentIndex()!=0)return fail(__LINE__,"reset sidebar filter");
        for(int index=1;index<=4;++index){
            pages->setCurrentIndex(0);
            pages->setCurrentIndex(index);
            if(pages->currentIndex()!=index)return fail(__LINE__, "page switch");
        }
        pages->setCurrentIndex(1);
        QTemporaryDir temp;
        if(!temp.isValid()||!QSqlDatabase::isDriverAvailable("QSQLITE"))return fail(__LINE__, "temporary database and SQLite");
        const auto fixture_path=temp.filePath("fixture.sqlite");
        const auto connection=QUuid::createUuid().toString(QUuid::Id128);
        QString fixture_error;
        bool built=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
            db.setDatabaseName(fixture_path);
            if(!db.open())fixture_error="Open database: "+db.lastError().text();
            else if(!db.transaction())fixture_error="Begin transaction: "+db.lastError().text();
            else {
                const auto exec=[&](const QString& sql,const QVariantList& values=QVariantList()){
                    QSqlQuery query(db);
                    if(!query.prepare(sql)){
                        fixture_error="Prepare: "+sql+" | "+query.lastError().text();return false;
                    }
                    for(qsizetype index=0;index<values.size();++index)
                        query.bindValue(static_cast<int>(index),values[index]);
                    if(!query.exec()){
                        fixture_error="Execute: "+sql+" | "+query.lastError().text();return false;
                    }
                    return true;
                };
                built=exec("CREATE TABLE metadata(key TEXT,value TEXT)")&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"status","complete"})&&
                    exec("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT,sha TEXT)")&&
                    exec("CREATE TABLE grouped(category TEXT,representative INTEGER,member INTEGER)")&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"summary",QString::fromLatin1(R"json({"complete":true,"review_only":true,"mutation_authorized":false,"files":202,"exact_groups":1,"review_groups":0,"edges":201})json")})&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"library",temp.path()});
                for(int i=1;built&&i<=202;++i){
                    built=exec("INSERT INTO file VALUES(?,?,?)",{i,QString("%1.png").arg(i),QString(64,'a')});
                    if(built&&i>1)built=exec("INSERT INTO grouped VALUES(?,?,?)",{"exact",1,i});
                }
                if(built&&!db.commit()){
                    fixture_error="Commit: "+db.lastError().text();built=false;
                }
                if(!built)db.rollback();
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(connection);
        if(!built)return fail(__LINE__,qPrintable("review fixture creation: "+fixture_error));
        database_=fixture_path;review_root_=temp.path();library_->setText(review_root_);page_offset_=0;
        load_groups();
        if(groups_->topLevelItemCount()!=200||!next_->isEnabled()||previous_->isEnabled()||
            queue->count()!=200||!overview_next_->isEnabled()||overview_previous_->isEnabled()||
            !overview_compare_->isEnabled()||!overview_archive_->isEnabled()||
            !compare_button->isEnabled()||!archive_selected_action->isEnabled()||!archive_exact_action->isEnabled()||
            video_compare_action->isEnabled()||!keeper_advice_action->isEnabled()||
            dashboard_values_.size()!=4||dashboard_values_[0]->text()!=QLocale().toString(202)||
            dashboard_values_[1]->text()!=QLocale().toString(1)||!dashboard_chart_->available()||
            dashboard_chart_->exact()!=1||dashboard_chart_->similar()!=0)return fail(__LINE__, "review counts and selected actions");
        const auto snapshot=qEnvironmentVariable("MEDIA_DESKTOP_SNAPSHOT");
        if(!snapshot.isEmpty()){
            pages->setCurrentIndex(0);
            QApplication::processEvents();
            if(!grab().save(snapshot))return fail(__LINE__, "workspace screenshot");
            pages->setCurrentIndex(1);
        }
        overview_filter_->setCurrentIndex(2);
        if(queue->count()!=0||overview_compare_->isEnabled()||compare_button->isEnabled()||
            archive_selected_action->isEnabled()||archive_exact_action->isEnabled()||video_compare_action->isEnabled())return fail(__LINE__, "filtered selection safety");
        overview_filter_->setCurrentIndex(0);
        if(queue->count()!=200||!overview_compare_->isEnabled())return fail(__LINE__, "restore review selection");
        queue->setCurrentRow(1);
        if(groups_->currentItem()!=groups_->topLevelItem(1))return fail(__LINE__, "selection synchronization");
        next_->click();
        if(groups_->topLevelItemCount()!=1||queue->count()!=1||next_->isEnabled()||!previous_->isEnabled())return fail(__LINE__, "next page");
        previous_->click();
        if(groups_->topLevelItemCount()!=200)return fail(__LINE__, "previous page");
        const auto original=review_root_;review_root_=temp.filePath("missing");load_groups();
        if(groups_->topLevelItemCount()!=0)return fail(__LINE__, "invalid review identity");
        review_root_=original;load_groups();invalidate_review();
        if(groups_->topLevelItemCount()!=0||queue->count()!=0||overview_compare_->isEnabled()||
            next_->isEnabled()||previous_->isEnabled()||
            dashboard_source_->text()!="No completed review"||dashboard_chart_->available()||
            compare_button->isEnabled()||archive_selected_action->isEnabled()||
            archive_exact_action->isEnabled()||video_compare_action->isEnabled()||keeper_advice_action->isEnabled())return fail(__LINE__, "review invalidation");
        const auto audio_db=temp.filePath("audio.sqlite");
        const auto audio_connection=QUuid::createUuid().toString(QUuid::Id128);
        QString audio_error;
        bool audio_built=false;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",audio_connection);db.setDatabaseName(audio_db);
            if(!db.open())audio_error="Open database: "+db.lastError().text();
            else if(!db.transaction())audio_error="Begin transaction: "+db.lastError().text();
            else {
                const auto exec=[&](const QString& sql,const QVariantList& values=QVariantList()){
                    QSqlQuery query(db);
                    if(!query.prepare(sql)){
                        audio_error="Prepare: "+sql+" | "+query.lastError().text();return false;
                    }
                    for(qsizetype index=0;index<values.size();++index)
                        query.bindValue(static_cast<int>(index),values[index]);
                    if(!query.exec()){
                        audio_error="Execute: "+sql+" | "+query.lastError().text();return false;
                    }
                    return true;
                };
                audio_built=exec("CREATE TABLE metadata(key TEXT,value TEXT)")&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"status","complete"})&&
                    exec("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT)")&&
                    exec("INSERT INTO file VALUES(1,'a.wav'),(2,'b.wav')")&&
                    exec("CREATE TABLE edge(a INTEGER,b INTEGER,evidence TEXT)")&&
                    exec("INSERT INTO edge VALUES(1,2,'{}')")&&
                    exec("CREATE TABLE edit_edge(a INTEGER,b INTEGER,evidence TEXT)")&&
                    exec("INSERT INTO edit_edge VALUES(1,2,'{}')")&&
                    exec("INSERT INTO metadata VALUES(?,?)",{"library",temp.path()});
                if(audio_built&&!db.commit()){
                    audio_error="Commit: "+db.lastError().text();audio_built=false;
                }
                if(!audio_built)db.rollback();
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(audio_connection);
        if(!audio_built)return fail(__LINE__,qPrintable("audio fixture creation: "+audio_error));
        QList<QStringList> rows;bool more{};QString error;
        if(!(audio_page(audio_db,temp.path(),0,rows,more,error)&&rows.size()==2&&!more&&
            !audio_page(audio_db,temp.filePath("missing"),0,rows,more,error)))return fail(__LINE__,"audio database qualification");
        const auto report=qEnvironmentVariable("MEDIA_DESKTOP_TEST_REPORT");
        if(!report.isEmpty()){
            QFile file(report);
            if(file.open(QIODevice::WriteOnly|QIODevice::Truncate))file.write("PASS\n");
        }
        return true;
    }
