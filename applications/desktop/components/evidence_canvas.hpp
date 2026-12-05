#pragma once
#include <QWidget>
#include <QPainter>
#include <QImage>
#include <QStyle>
#include <QSizePolicy>
#include <QPalette>

// Paint the whole evidence image within the available viewport; never use
// the pixmap as a layout minimum. Resizing does not change the evidence.
class EvidenceCanvas final : public QWidget {
public:
    explicit EvidenceCanvas(QWidget* parent=nullptr):QWidget(parent){
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        setMinimumSize(1,1);
    }
    void set_image(const QImage& image){image_=image;update();}
    void clear(){set_image(QImage{});}
    QRect fitted_rect()const{
        if(image_.isNull()||width()<1||height()<1)return {};
        return QStyle::alignedRect(Qt::LeftToRight,Qt::AlignCenter,
            image_.size().scaled(size(),Qt::KeepAspectRatio),rect());
    }
    QSize sizeHint()const override{return {480,320};}
    QSize minimumSizeHint()const override{return {1,1};}
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.fillRect(rect(),palette().brush(QPalette::Base));
        const auto fit=fitted_rect();
        if(!fit.isEmpty()){
            painter.setRenderHint(QPainter::SmoothPixmapTransform,true);
            painter.drawImage(fit,image_);
        }
    }
private:
    QImage image_;
};
