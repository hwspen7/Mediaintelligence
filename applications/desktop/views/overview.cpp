#include "../shell/main_window.hpp"

void Window::build_overview(){
        auto* home=create_page("Overview","overviewPage",DesktopGlyph::Home);
        auto* main_split=new QSplitter(Qt::Horizontal);
        main_split->setChildrenCollapsible(false);
        home->addWidget(main_split,1);
        auto* queue_pane=new QWidget;
        queue_pane->setObjectName("queuePane");
        auto* queue_layout=new QVBoxLayout(queue_pane);
        queue_layout->setContentsMargins(0,0,0,0);
        queue_layout->setSpacing(0);
        auto* queue_heading=new QLabel("Match groups");
        queue_heading->setObjectName("queueTitle");
        queue_heading->setContentsMargins(15,16,0,9);
        queue_layout->addWidget(queue_heading);
        overview_filter_->setObjectName("overviewFilter");
        overview_filter_->addItems({"All","Exact","Similar"});
        queue_layout->addWidget(overview_filter_);
        overview_queue_->setObjectName("overviewQueue");
        overview_queue_->setAccessibleName("Match candidates");
        overview_queue_->setWordWrap(false);
        overview_queue_->setMouseTracking(true);
        queue_layout->addWidget(overview_queue_,1);
        auto* queue_pagination=new QHBoxLayout;
        queue_pagination->setContentsMargins(8,7,8,7);
        queue_pagination->addWidget(overview_previous_);
        queue_pagination->addWidget(overview_next_);
        queue_layout->addLayout(queue_pagination);
        main_split->addWidget(queue_pane);

        auto* detail_scroll=new QScrollArea;
        detail_scroll->setObjectName("detailScroll");
        detail_scroll->setWidgetResizable(true);
        auto* detail=new QWidget;
        auto* detail_layout=new QVBoxLayout(detail);
        detail_layout->setContentsMargins(18,14,18,18);
        detail_layout->setSpacing(11);
        auto* library_bar=new QHBoxLayout;
        auto* library_summary=new QLabel("Media library");
        library_summary->setObjectName("workspaceTitle");
        library_summary->setTextFormat(Qt::PlainText);
        library_summary->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        library_bar->addWidget(library_summary,1);
        auto* choose_library=new QPushButton("Change library");
        choose_library->setObjectName("chooseLibrary");
        library_bar->addWidget(choose_library);
        auto* open_settings=new QPushButton("Settings");
        open_settings->setObjectName("openSettings");
        library_bar->addWidget(open_settings);
        detail_layout->addLayout(library_bar);
        auto* metrics=new QFrame;
        metrics->setObjectName("metricsStrip");
        auto* metrics_layout=new QHBoxLayout(metrics);
        metrics_layout->setContentsMargins(0,10,0,12);
        metrics_layout->setSpacing(8);
        const QStringList metric_names{"Files","Exact groups","Similar groups","Relations"};
        for(int index=0;index<metric_names.size();++index){
            if(index){auto* divider=new QFrame;divider->setObjectName("metricDivider");divider->setFixedWidth(1);metrics_layout->addWidget(divider);}
            auto* metric=new QVBoxLayout;
            metric->setSpacing(2);
            auto* value=new QLabel;
            value->setObjectName(QString("dashboardValue%1").arg(index));
            value->setProperty("role","metricValue");
            value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            auto* label=new QLabel(metric_names[index]);
            label->setProperty("role","metricLabel");
            metric->addWidget(value);
            metric->addWidget(label);
            dashboard_values_.push_back(value);
            metrics_layout->addLayout(metric,1);
        }
        detail_layout->addWidget(metrics);
        auto* selected_bar=new QHBoxLayout;
        selected_title_->setObjectName("selectedTitle");
        selected_title_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        selected_bar->addWidget(selected_title_,1);
        selected_bar->addWidget(overview_compare_);
        overview_archive_->setObjectName("overviewArchive");
        mark_primary(overview_archive_);
        selected_bar->addWidget(overview_archive_);
        detail_layout->addLayout(selected_bar);
        auto* selected_files=new QFrame;
        selected_files->setObjectName("detailFile");
        auto* selected_layout=new QFormLayout(selected_files);
        selected_layout->setContentsMargins(13,12,13,12);
        selected_layout->setVerticalSpacing(12);
        selected_candidate_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        selected_keeper_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        selected_layout->addRow("Candidate",selected_candidate_);
        selected_layout->addRow("Keeper",selected_keeper_);
        selected_layout->addRow("SHA-256",selected_hash_);
        detail_layout->addWidget(selected_files);
        dashboard_source_=new QLabel("No completed review",detail);
        dashboard_source_->hide();
        auto* analysis_title=new QLabel("Group counts");
        analysis_title->setObjectName("sectionTitle");
        detail_layout->addWidget(analysis_title);
        dashboard_chart_=new MatchChart;
        dashboard_chart_->setObjectName("matchChart");
        detail_layout->addWidget(dashboard_chart_);
        detail_layout->addStretch(1);
        auto* home_review_actions=new QHBoxLayout;
        auto* start_review=new QPushButton("Scan library");
        start_review->setObjectName("startDashboardReview");
        mark_primary(start_review);
        auto* open_report=new QPushButton("Open review");
        open_report->setObjectName("openDashboardReview");
        home_review_actions->addWidget(start_review);
        home_review_actions->addWidget(open_report);
        home_review_actions->addStretch();
        detail_layout->addLayout(home_review_actions);
        detail_scroll->setWidget(detail);
        main_split->addWidget(detail_scroll);
        main_split->setSizes({330,690});
        dashboard_animation_=new QVariantAnimation(this);
        dashboard_animation_->setDuration(300);
        dashboard_animation_->setEasingCurve(QEasingCurve::OutCubic);
        connect(dashboard_animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& fraction){
            if(dashboard_chart_)dashboard_chart_->set_fraction(fraction.toReal());
        });
        clear_dashboard();
        const auto refresh_summary=[this,library_summary]{
            const auto location=library_->text().trimmed().isEmpty()?QString("Media library"):QDir::toNativeSeparators(path(library_));
            library_summary->setText(library_->text().trimmed().isEmpty()?location:QFileInfo(location).fileName());
            library_summary->setToolTip(location);
        };
        for(auto* edit:{python_,repo_,bin_,workspace_,library_,model_,sha_})
            connect(edit,&QLineEdit::textChanged,this,refresh_summary);
        refresh_summary();
        connect(library_,&QLineEdit::textChanged,this,[this]{refresh_dashboard();refresh_overview_rows();});
        connect(choose_library,&QPushButton::clicked,this,[this]{
            const auto selected=QFileDialog::getExistingDirectory(this,"Choose media library",library_->text());
            if(!selected.isEmpty())library_->setText(selected);
        });
        connect(open_settings,&QPushButton::clicked,this,[this]{pages_->setCurrentIndex(5);});
}

void Window::update_overview_detail(){
        const auto* item=groups_->currentItem();
        const bool valid=item&&dashboard_source_&&dashboard_source_->text()=="Completed review";
        selected_title_->setText(valid?QFileInfo(item->text(2)).fileName():"No review open");
        selected_candidate_->setText(valid?QFileInfo(item->text(2)).fileName():QString());
        selected_keeper_->setText(valid?QFileInfo(item->text(3)).fileName():QString());
        const auto source_sha=valid?item->data(2,Qt::UserRole).toString():QString();
        const auto keeper_sha=valid?item->data(3,Qt::UserRole).toString():QString();
        selected_hash_->setText(valid?(QRegularExpression("^[0-9a-f]{64}$").match(source_sha).hasMatch()&&
            QRegularExpression("^[0-9a-f]{64}$").match(keeper_sha).hasMatch()?
            (source_sha==keeper_sha?"Matching":"Different"):"Unavailable"):QString());
        selected_candidate_->setToolTip(valid?item->data(0,Qt::UserRole).toString():QString());
        selected_keeper_->setToolTip(valid?item->data(1,Qt::UserRole).toString():QString());
        overview_compare_->setEnabled(valid);
        const bool archivable=valid&&(item->text(0)=="exact"||item->text(0)=="near");
        overview_archive_->setEnabled(archivable);
        if(auto* button=findChild<QToolButton*>("commandCompare"))button->setEnabled(valid);
        if(auto* action=findChild<QAction*>("commandArchiveSelected"))action->setEnabled(archivable);
        if(auto* action=findChild<QAction*>("commandArchiveExact"))action->setEnabled(valid&&item->text(0)=="exact");
        if(auto* action=findChild<QAction*>("commandKeeperAdvice"))
            action->setEnabled(dashboard_source_&&dashboard_source_->text()=="Completed review");
        if(auto* action=findChild<QAction*>("commandVideoCompare"))
            action->setEnabled(valid&&is_video(item->data(0,Qt::UserRole).toString())&&is_video(item->data(1,Qt::UserRole).toString()));
    }

void Window::refresh_overview_rows(){
        const QSignalBlocker blocked(overview_queue_);
        const auto old=groups_->currentItem();
        const int old_index=old?groups_->indexOfTopLevelItem(old):-1;
        overview_queue_->clear();
        const bool valid=dashboard_source_&&dashboard_source_->text()=="Completed review";
        if(valid){
            const int category=overview_filter_->currentIndex();
            for(int i=0;i<groups_->topLevelItemCount();++i){
                auto* row=groups_->topLevelItem(i);
                if((category==1&&row->text(0)!="exact")||(category==2&&row->text(0)!="near"))continue;
                auto* entry=new QListWidgetItem(desktop_icon(DesktopGlyph::Duplicate,QColor("#771719")),
                    QString("%1\n%2  ·  %3").arg(QFileInfo(row->text(2)).fileName(),
                        row->text(0)=="near"?"Similar":row->text(0),QFileInfo(row->text(3)).fileName()),overview_queue_);
                entry->setData(Qt::UserRole,i);
                entry->setSizeHint(QSize(0,61));
                entry->setToolTip(row->text(2)+"\n"+row->text(3));
                if(i==old_index)overview_queue_->setCurrentItem(entry);
            }
            if(overview_queue_->currentRow()<0&&overview_queue_->count()>0)overview_queue_->setCurrentRow(0);
        }
        if(auto* entry=overview_queue_->currentItem())groups_->setCurrentItem(groups_->topLevelItem(entry->data(Qt::UserRole).toInt()));
        else groups_->setCurrentItem(nullptr);
        overview_previous_->setEnabled(valid&&previous_->isEnabled());
        overview_next_->setEnabled(valid&&next_->isEnabled());
        if(auto* button=findChild<QPushButton*>("startDashboardReview"))button->setVisible(!valid);
        if(auto* button=findChild<QPushButton*>("openDashboardReview"))button->setVisible(!valid);
        update_overview_detail();
    }

void Window::clear_dashboard(){
        if(dashboard_animation_)dashboard_animation_->stop();
        for(auto* label:dashboard_values_)label->setText(QString::fromUtf8("\xE2\x80\x94"));
        if(dashboard_chart_)dashboard_chart_->clear();
        if(dashboard_source_)dashboard_source_->setText("No completed review");
        refresh_library_index();
    }

void Window::refresh_dashboard(){
        clear_dashboard();
        if(home_)home_->set_review_summary(-1);
        if(!dashboard_source_||database_.isEmpty()||review_root_.isEmpty()||library_->text().trimmed().isEmpty())return;
        const auto root=QFileInfo(path(library_)).canonicalFilePath();
        if(root.isEmpty()||root!=QFileInfo(review_root_).canonicalFilePath())return;
        const auto connection="dashboard-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        QJsonObject summary;
        {
            auto db=QSqlDatabase::addDatabase("QSQLITE",connection);
            db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=100");
            db.setDatabaseName(database_);
            if(db.open()){
                QSqlQuery q(db);
                if(q.exec("SELECT value FROM metadata WHERE key='status'")&&q.next()&&q.value(0).toString()=="complete"&&
                   q.exec("SELECT value FROM metadata WHERE key='library'")&&q.next()&&
                   QFileInfo(q.value(0).toString()).canonicalFilePath()==root&&
                   q.exec("SELECT substr(value,1,262145) FROM metadata WHERE key='summary'")&&q.next()){
                    const auto bytes=q.value(0).toString().toUtf8();
                    if(bytes.size()<=262144)summary=json(bytes);
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(connection);
        if(!summary.value("complete").toBool()||!summary.value("review_only").toBool()||
            summary.value("mutation_authorized").toBool(true))return;
        const QStringList keys{"files","exact_groups","review_groups","edges"};
        QList<qint64> counts;
        for(const auto& key:keys){
            const auto field_value=summary.value(key);
            const auto count=field_value.toInteger(-1);
            if(!field_value.isDouble()||count<0||count>9007199254740991LL)return;
            counts.push_back(count);
        }
        if(counts[1]>counts[0]||counts[2]>counts[0])return;
        for(int i=0;i<4;++i)dashboard_values_[i]->setText(QLocale().toString(counts[i]));
        dashboard_source_->setText("Completed review");
        if(home_){
            const auto candidates=summary.value("exact_candidate_count").toInteger(-1);
            const auto candidate_bytes=summary.value("exact_candidate_logical_bytes").toInteger(-1);
            if(candidates>=0&&candidates<=counts[0]&&candidate_bytes>=0)
                home_->set_review_summary(counts[1],candidates,candidate_bytes);
            else home_->set_review_summary(counts[1]);
        }
        refresh_library_index();
        if(dashboard_chart_)dashboard_chart_->set_counts(counts[1],counts[2]);
        if(dashboard_animation_&&isVisible()&&!QApplication::arguments().contains("--self-test")){
            dashboard_chart_->set_fraction(0.0);
            dashboard_animation_->setStartValue(0.0);
            dashboard_animation_->setEndValue(1.0);
            dashboard_animation_->start();
        }
    }

