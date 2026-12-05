#pragma once
#include <QWidget>
#include <QPainter>
#include <QPointer>

// Paint only the stationary gutter; avoid offscreen rendering the media grid.
class WorkspaceBand final : public QWidget {
public:
    explicit WorkspaceBand(QWidget* parent=nullptr):QWidget(parent){}
    void set_surface(QWidget* surface){surface_=surface;update();}
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(),QColor("#f5f3f3"));
        if(!surface_)return;
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        const QRectF face(surface_->geometry());
        for(int layer=4;layer>=1;--layer){
            QColor shade("#493536");
            shade.setAlpha(3+(4-layer)*2);
            painter.setBrush(shade);
            painter.drawRoundedRect(face.adjusted(-layer,-1,layer,layer).translated(0,1),12,12);
        }
    }
private:
    QPointer<QWidget> surface_;
};
