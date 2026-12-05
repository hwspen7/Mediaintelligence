#include "main_window.hpp"
#include "window_frame.hpp"
#include <QShowEvent>
#include <QResizeEvent>
#include "../components/title_bar.hpp"
#include "../components/workspace_band.hpp"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#endif

Window::Window(){
        setWindowTitle("MediaIntelligence");
        setWindowFlag(Qt::FramelessWindowHint);
        resize(1280,760);
        setMinimumSize(1000,650);
        setFont(QFont("Segoe UI",9));
        panel_->setObjectName("desktopShell");
        QFile theme(":/desktop/desktop.qss");
        if(!theme.open(QIODevice::ReadOnly))qFatal("Desktop theme resource is unavailable");
        setStyleSheet(QString::fromUtf8(theme.readAll()));
        auto* shell=new QVBoxLayout(panel_);
        shell->setContentsMargins(0,0,0,0);
        shell->setSpacing(0);
        auto* header=new TitleBar;
        header->setObjectName("appHeader");
        header->setFixedHeight(40);
        auto* header_layout=new QHBoxLayout(header);
        header_layout->setContentsMargins(14,0,0,0);
        header_layout->setSpacing(0);
        auto* brand=new QLabel("▣   MediaIntelligence");
        brand->setObjectName("brand");
        brand->setAttribute(Qt::WA_TransparentForMouseEvents);
        header_layout->addWidget(brand);
        header_layout->addStretch();
        const auto caption_button=[header_layout](const QString& symbol,const char* name,const QString& label){
            auto* button=new QToolButton;
            button->setObjectName(name);
            button->setProperty("role","captionButton");
            button->setText(symbol);
            button->setToolTip(label);
            button->setAccessibleName(label);
            button->setFixedSize(46,40);
            header_layout->addWidget(button);
            return button;
        };
        auto* minimize=caption_button("−","windowMinimize","Minimize");
        maximize_button_=caption_button("□","windowMaximize","Maximize");
        auto* close=caption_button("×","windowClose","Close");
        connect(minimize,&QToolButton::clicked,this,&QWidget::showMinimized);
        connect(maximize_button_,&QToolButton::clicked,this,[this]{
            if(isMaximized())showNormal();
            else showMaximized();
        });
        connect(close,&QToolButton::clicked,this,&QWidget::close);
        shell->addWidget(header);
        auto* ribbon=new QFrame;
        ribbon->setObjectName("commandRibbon");
        ribbon->setFixedHeight(78);
        auto* ribbon_layout=new QHBoxLayout(ribbon);
        ribbon_layout->setContentsMargins(8,5,8,5);
        ribbon_layout->setSpacing(3);
        auto* ribbon_band=new QWidget;
        ribbon_band->setObjectName("ribbonBand");
        auto* ribbon_band_layout=new QVBoxLayout(ribbon_band);
        ribbon_band_layout->setContentsMargins(6,5,6,5);
        ribbon_band_layout->setSpacing(0);
        ribbon_band_layout->addWidget(ribbon);
        shell->addWidget(ribbon_band);

        auto* body_band=new WorkspaceBand;
        body_band->setObjectName("workspaceBand");
        auto* band_layout=new QVBoxLayout(body_band);
        band_layout->setContentsMargins(6,1,6,7);
        band_layout->setSpacing(0);
        auto* body=new QFrame;
        body->setObjectName("workspaceSurface");
        body_band->set_surface(body);
        auto* body_layout=new QHBoxLayout(body);
        body_layout->setContentsMargins(3,3,3,3);
        body_layout->setSpacing(3);
        band_layout->addWidget(body,1);
        shell->addWidget(body_band,1);
        auto* folder_pane=new QWidget;
        folder_pane->setObjectName("folderPane");
        folder_pane->setFixedWidth(212);
        auto* folder_layout=new QVBoxLayout(folder_pane);
        folder_layout->setContentsMargins(10,10,10,9);
        folder_layout->setSpacing(6);
        auto* folder_title=new QLabel("Library");
        folder_title->setObjectName("folderTitle");
        folder_layout->addWidget(folder_title);
        auto* folders=new QListWidget;
        folders->setObjectName("folderNavigation");
        folders->setAccessibleName("Workspace navigation");
        folders->setIconSize(QSize(19,19));
        folders->setMouseTracking(true);
        folders->setSpacing(2);
        folders->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        folder_layout->addWidget(folders,1);
        task_state_->setObjectName("taskState");
        folder_layout->addWidget(task_state_);
        task_state_->hide();
        semantic_activity_->setObjectName("taskState");semantic_activity_->setTextFormat(Qt::PlainText);semantic_activity_->setWordWrap(true);
        folder_layout->addWidget(semantic_activity_);semantic_activity_->hide();
        connect(&semantic_timer_,&QTimer::timeout,this,[this]{
            update_semantic_activity();
            if(!semantic_running_||!semantic_process_||semantic_cancel_requested_||!semantic_clock_.isValid())return;
            const bool loading=QStringList{"Verifying model","Loading model","Initializing inference","Checking inference"}.contains(semantic_stage_);
            if(loading&&semantic_clock_.elapsed()>300000){
                semantic_timeout_=true;
                semantic_stderr_=(QString("Model initialization exceeded five minutes at ")+semantic_stage_+
                    ". Check the local inference runtime and GPU driver, then retry.").toUtf8();
#ifdef Q_OS_WIN
                if(semantic_job_)TerminateJobObject(static_cast<HANDLE>(semantic_job_),125);
#endif
                semantic_process_->kill();semantic_timer_.stop();
            }
        });
        body_layout->addWidget(folder_pane);
        auto* work=new QWidget;
        work->setObjectName("workspaceContent");
        auto* work_layout=new QVBoxLayout(work);
        work_layout->setContentsMargins(0,0,0,0);
        work_layout->setSpacing(0);
        body_layout->addWidget(work,1);
        auto* pages=new QStackedWidget;
        pages->setObjectName("desktopPages");
        work_layout->addWidget(pages,1);
        // Fade the incoming page without moving or relaying out its controls.
        auto* fade=new QPropertyAnimation(pages);
        fade->setPropertyName("opacity");
        fade->setDuration(140);
        fade->setEasingCurve(QEasingCurve::OutCubic);
        connect(fade,&QPropertyAnimation::finished,pages,[fade]{
            if(auto* effect=qobject_cast<QGraphicsOpacityEffect*>(fade->targetObject())){effect->setOpacity(1.0);effect->setEnabled(false);}
        });
        connect(pages,&QStackedWidget::currentChanged,pages,[pages,fade](int index){
            if(index<0||index>=pages->count())return;
            fade->stop();
            if(auto* prior=qobject_cast<QGraphicsOpacityEffect*>(fade->targetObject())){prior->setOpacity(1.0);prior->setEnabled(false);}
            if(!pages->isVisible()||QApplication::arguments().contains("--self-test"))return;
            auto* current=pages->currentWidget();
            auto* effect=qobject_cast<QGraphicsOpacityEffect*>(current->graphicsEffect());
            if(!effect){
                if(current->graphicsEffect())return;
                effect=new QGraphicsOpacityEffect(current);
                current->setGraphicsEffect(effect);
            }
            effect->setEnabled(true);
            fade->setTargetObject(effect);
            fade->setStartValue(0.86);
            fade->setEndValue(1.0);
            fade->start();
        });
        setCentralWidget(panel_);
        pages_=pages;
        build_overview();
        build_review();
        build_image();
        build_audio();
        build_file_operations();
        home_=new HomePage;
        build_settings();
        const auto launchArguments=QCoreApplication::arguments();
        if(!launchArguments.contains("--self-test")&&!launchArguments.contains("--business-self-test")&&!launchArguments.contains("--thumbnail-self-test")&&!launchArguments.contains("--smoke")&&!launchArguments.contains("--dashboard-e2e"))configure_default_runtime();
        build_library();
        pages->addWidget(home_);
        build_scan();
        build_services();
        library_view_->bind_path_change([this]{update_scan_path();});
        home_->bind_directory([this](const QString& folder){
            if(!library_view_)return;
            library_->setText(folder);library_view_->set_library(folder);library_view_->select_mode(LibraryView::Mode::All);
            pages_->setCurrentIndex(6);
            if(auto* sidebar=findChild<QListWidget*>("folderNavigation"))sidebar->setCurrentRow(1);
        });
        home_->bind_actions([this]{choose_library_source();},[this]{if(!scan_active_)pages_->setCurrentIndex(0);},
            [this]{if(!scan_active_){pages_->setCurrentIndex(5);settings_pages_->setCurrentIndex(0);}});
        connect(pages,&QStackedWidget::currentChanged,this,[this](int index){if(index==7)refresh_dashboard();});
        connect_navigation(folders,folder_title);
        build_ribbon(ribbon_layout);
        auto* libraryTools=library_view_->footer();
        // Keep identical command geometry on every page; reserve only the
        // trailing space for contextual Library controls.
        auto* contextTools=new QWidget(ribbon);contextTools->setFixedWidth(184);
        auto* contextLayout=new QHBoxLayout(contextTools);contextLayout->setContentsMargins(0,0,0,0);contextLayout->setSpacing(0);contextLayout->addWidget(libraryTools);
        ribbon_layout->addWidget(contextTools,0,Qt::AlignRight|Qt::AlignVCenter);
        // Keep the original Home command dimensions on all pages. Only the
        // trailing stretch can absorb width changes; no command may shrink.
        for(int i=0;i<ribbon_layout->count();++i){
            auto* item=ribbon_layout->itemAt(i);auto* command=item?qobject_cast<QToolButton*>(item->widget()):nullptr;
            if(command){command->ensurePolished();command->setFixedSize(76,66);command->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed); }
        }
        ribbon_layout->invalidate();ribbon_layout->activate();
        const auto bandMargins=ribbon_band_layout->contentsMargins();
        const int ribbonMinimum=ribbon_layout->minimumSize().width()+bandMargins.left()+bandMargins.right()+2;
        setMinimumWidth(qMax(minimumWidth(),ribbonMinimum));
        const auto updateLibraryTools=[libraryTools](int index){libraryTools->setVisible(index==6);};
        connect(pages,&QStackedWidget::currentChanged,this,updateLibraryTools);
        updateLibraryTools(pages->currentIndex());
        pages->setCurrentIndex(7);
        const auto test=QCoreApplication::arguments();
        if(!test.contains("--self-test")&&!test.contains("--business-self-test")&&!test.contains("--thumbnail-self-test")&&!test.contains("--smoke")&&!test.contains("--dashboard-e2e"))
            QTimer::singleShot(0,home_,[this]{home_->refresh();home_->first_launch();});
        bind_tasks();
        bind_library_actions();
        bind_media_actions();
        bind_transaction_actions();
}

void Window::showEvent(QShowEvent* event){
    QMainWindow::showEvent(event);
    desktop_frame::apply(*this);
}

void Window::resizeEvent(QResizeEvent* event){
    QMainWindow::resizeEvent(event);
    desktop_frame::resize(*this);
}

void Window::changeEvent(QEvent* event){
        QMainWindow::changeEvent(event);
        if(event->type()==QEvent::WindowStateChange&&isVisible())desktop_frame::apply(*this);
        if(event->type()==QEvent::WindowStateChange&&maximize_button_){
            const bool maximized=isMaximized();
            maximize_button_->setText(maximized?"❐":"□");
            maximize_button_->setToolTip(maximized?"Restore":"Maximize");
            maximize_button_->setAccessibleName(maximized?"Restore":"Maximize");
        }
    }
#ifdef Q_OS_WIN
bool Window::nativeEvent(const QByteArray& event_type,void* message,qintptr* result){
        if(event_type=="windows_generic_MSG"&&!isMaximized()&&!isFullScreen()){
            const auto* msg=static_cast<MSG*>(message);
            if(msg->message==WM_NCHITTEST){
                RECT bounds{};
                if(::GetWindowRect(msg->hwnd,&bounds)){
                    const int border=std::max(6,qRound(6*devicePixelRatioF()));
                    const int x=GET_X_LPARAM(msg->lParam),y=GET_Y_LPARAM(msg->lParam);
                    const bool left=x>=bounds.left&&x<bounds.left+border;
                    const bool right=x<bounds.right&&x>=bounds.right-border;
                    const bool top=y>=bounds.top&&y<bounds.top+border;
                    const bool bottom=y<bounds.bottom&&y>=bounds.bottom-border;
                    if(left||right||top||bottom){
                        *result=top?(left?HTTOPLEFT:right?HTTOPRIGHT:HTTOP):
                            bottom?(left?HTBOTTOMLEFT:right?HTBOTTOMRIGHT:HTBOTTOM):
                            left?HTLEFT:HTRIGHT;
                        return true;
                    }
                }
            }
        }
        return QMainWindow::nativeEvent(event_type,message,result);
    }
#endif
void Window::closeEvent(QCloseEvent* event){
        if((scan_active_&&scan_kind_!=3)||(!scan_active_&&scan_worker_)){
            scan_close_pending_=true;
            event->ignore();hide();
            if(scan_active_)cancel_scan();
            else complete_scan_close();
            return;
        }
        // A read-only classification is cancellable. Only foreground work
        // with an independent transaction lifecycle retains the close guard.
        if(semantic_running_||(scan_active_&&scan_kind_==3)){
            if(process_.state()!=QProcess::NotRunning&&!scan_active_){
                cancel_semantic_job();
                append("Close after the active foreground operation finishes.");
                event->ignore();return;
            }
            semantic_close_pending_=true;
            event->ignore();hide();
            if(semantic_running_)cancel_semantic_job();
            else if(scan_active_)cancel_scan();
            else complete_semantic_close();
            return;
        }
        if(process_.state()!=QProcess::NotRunning||scan_active_||scan_worker_){
            append("Active foreground task: close is disabled until completion.");
            event->ignore();return;
        }
        QMainWindow::closeEvent(event);
    }
