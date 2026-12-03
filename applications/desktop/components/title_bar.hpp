#pragma once
#include <QFrame>
#include <QMouseEvent>
#include <QWindow>

class TitleBar final : public QFrame {
protected:
    void mousePressEvent(QMouseEvent* event) override {
        if(event->button()==Qt::LeftButton){
            if(auto* handle=window()->windowHandle();handle&&handle->startSystemMove()){
                event->accept();return;
            }
        }
        QFrame::mousePressEvent(event);
    }
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if(event->button()==Qt::LeftButton){
            if(window()->isMaximized())window()->showNormal();
            else window()->showMaximized();
            event->accept();return;
        }
        QFrame::mouseDoubleClickEvent(event);
    }
};
