#include "main_window.hpp"
#include "window_frame.hpp"
#include <QShowEvent>
#include <QResizeEvent>
#include "../components/title_bar.hpp"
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

        auto* body=new QWidget;
        auto* body_layout=new QHBoxLayout(body);
        body_layout->setContentsMargins(0,0,0,0);
        body_layout->setSpacing(0);
        shell->addWidget(body,1);
        auto* folder_pane=new QWidget;
        folder_pane->setObjectName("folderPane");
        folder_pane->setFixedWidth(212);
        auto* folder_layout=new QVBoxLayout(folder_pane);
        folder_layout->setContentsMargins(12,15,12,12);
        folder_layout->setSpacing(9);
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
        body_layout->addWidget(folder_pane);
        auto* work=new QWidget;
        auto* work_layout=new QVBoxLayout(work);
        work_layout->setContentsMargins(0,0,0,0);
        work_layout->setSpacing(0);
        body_layout->addWidget(work,1);
        auto* pages=new QStackedWidget;
        pages->setObjectName("desktopPages");
        work_layout->addWidget(pages,1);
        auto* slide=new QPropertyAnimation(pages);
        slide->setPropertyName("pos");
        slide->setDuration(160);
        slide->setEasingCurve(QEasingCurve::OutCubic);
        connect(slide,&QPropertyAnimation::finished,pages,[pages,slide]{
            if(auto* previous=qobject_cast<QWidget*>(slide->targetObject()))previous->move(pages->contentsRect().topLeft());
        });
        connect(pages,&QStackedWidget::currentChanged,pages,[pages,slide,previous_index=0](int index) mutable {
            if(index<0||index>=pages->count())return;
            slide->stop();
            if(auto* previous=qobject_cast<QWidget*>(slide->targetObject()))previous->move(pages->contentsRect().topLeft());
            const int direction=index>previous_index?1:-1;
            previous_index=index;
            auto* current=pages->currentWidget();
            const auto base=pages->contentsRect().topLeft();
            if(!pages->isVisible()||QApplication::arguments().contains("--self-test"))return;
            slide->setTargetObject(current);
            slide->setStartValue(base+QPoint(18*direction,0));
            slide->setEndValue(base);
            slide->start();
        });
        setCentralWidget(panel_);
        pages_=pages;
        build_overview();
        build_review();
        build_image();
        build_audio();
        build_file_operations();
        build_settings();
        build_library();
        folder_layout->addWidget(library_view_->footer());
        connect(pages,&QStackedWidget::currentChanged,this,[this](int index){library_view_->footer()->setVisible(index==6);});
        library_view_->footer()->setVisible(pages->currentIndex()==6);
        connect_navigation(folders,folder_title);
        build_ribbon(ribbon_layout);
        pages->setCurrentIndex(6);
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
        if(process_.state()!=QProcess::NotRunning){
            append("Active task: close is disabled until completion; do not interrupt a mutation.");
            event->ignore();return;
        }
        QMainWindow::closeEvent(event);
    }
