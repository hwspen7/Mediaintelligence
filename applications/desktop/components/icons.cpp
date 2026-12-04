#include "icons.hpp"
#include <QPixmap>
#include <QPainter>
#include <QPainterPath>

QIcon desktop_icon(DesktopGlyph glyph,const QColor& ink){
    const int resolution=glyph==DesktopGlyph::AudioCover?192:64;
    QPixmap canvas(resolution,resolution);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(resolution/24.0,resolution/24.0);
    QPen pen(ink,1.65,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    const auto line=[&](qreal x1,qreal y1,qreal x2,qreal y2){painter.drawLine(QPointF(x1,y1),QPointF(x2,y2));};
    const auto rect=[&](qreal x,qreal y,qreal w,qreal h){painter.drawRoundedRect(QRectF(x,y,w,h),2,2);};
    switch(glyph){
    case DesktopGlyph::Home:{
        QPainterPath outline;outline.moveTo(3,10);outline.lineTo(12,3);outline.lineTo(21,10);
        outline.lineTo(21,20);outline.lineTo(15,20);outline.lineTo(15,14);outline.lineTo(9,14);
        outline.lineTo(9,20);outline.lineTo(3,20);outline.closeSubpath();painter.drawPath(outline);break;
    }
    case DesktopGlyph::Duplicate:
        rect(8,7,12,14);painter.drawLine(QPointF(4,16),QPointF(4,5));line(4,5,15,5);break;
    case DesktopGlyph::Image:{
        rect(3,4,18,16);painter.drawEllipse(QPointF(8,9),1.6,1.6);
        QPainterPath peaks;peaks.moveTo(4,17);peaks.lineTo(10,12);peaks.lineTo(14,15);peaks.lineTo(17,11);peaks.lineTo(20,15);painter.drawPath(peaks);break;
    }
    case DesktopGlyph::Audio:
        line(3,10,3,14);line(7.5,6,7.5,18);line(12,3,12,21);line(16.5,7,16.5,17);line(21,10,21,14);break;
    case DesktopGlyph::AudioCover:{
        // Dedicated browser speaker cover, matching the burgundy line icon
        // family. No raster assets, OS icon lookup or media decode needed.
        painter.setPen(QPen(ink,.72,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        painter.drawRoundedRect(QRectF(6.2,3.2,11.6,17.6),1.05,1.05);
        painter.drawEllipse(QPointF(12,8.4),2.3,2.3);
        painter.drawEllipse(QPointF(12,8.4),.85,.85);
        painter.drawEllipse(QPointF(12,15.4),3.5,3.5);
        painter.drawEllipse(QPointF(12,15.4),1.4,1.4);
        for(const qreal x:{7.7,16.3})for(const qreal y:{4.7,19.3})
            painter.drawEllipse(QPointF(x,y),.38,.38);
        for(int wave=0;wave<3;++wave){
            const qreal offset=1.35*wave,top=8.8-offset,bottom=15.2+offset;
            QPainterPath left;left.moveTo(4.9-offset,top);
            left.quadTo(3.2-offset,12,4.9-offset,bottom);
            painter.drawPath(left);
            QPainterPath right;right.moveTo(19.1+offset,top);
            right.quadTo(20.8+offset,12,19.1+offset,bottom);
            painter.drawPath(right);
        }
        break;
    }
    case DesktopGlyph::Files:
        rect(4,3,12,16);line(8,8,12,8);line(8,12,12,12);line(19,7,19,21);line(19,21,8,21);break;
    case DesktopGlyph::Settings:
        line(4,6,20,6);line(4,12,20,12);line(4,18,20,18);
        painter.setBrush(Qt::white);painter.drawEllipse(QPointF(8,6),2,2);painter.drawEllipse(QPointF(16,12),2,2);painter.drawEllipse(QPointF(10,18),2,2);break;
    case DesktopGlyph::Folder:{
        QPainterPath folder;folder.moveTo(3,6);folder.lineTo(9,6);folder.lineTo(11,8);folder.lineTo(21,8);
        folder.lineTo(21,19);folder.lineTo(3,19);folder.closeSubpath();painter.drawPath(folder);break;
    }
    case DesktopGlyph::Arrow:
        line(5,12,19,12);line(14,7,19,12);line(14,17,19,12);break;
    case DesktopGlyph::Scan:
        line(3,8,3,3);line(3,3,8,3);line(16,3,21,3);line(21,3,21,8);
        line(3,16,3,21);line(3,21,8,21);line(16,21,21,21);line(21,16,21,21);
        line(3,12,21,12);break;
    case DesktopGlyph::Review:
        for(int i=0;i<3;++i){
            const qreal y=5.0+7.0*static_cast<qreal>(i);
            line(3,y,5,y+2);line(5,y+2,9,y-2);line(13,y,21,y);
        }
        break;
    case DesktopGlyph::Compare:
        rect(3,4,18,16);line(12,4,12,20);break;
    case DesktopGlyph::Video:
        rect(3,3,18,18);line(7,3,7,21);line(17,3,17,21);
        for(int y=8;y<=16;y+=4){line(3,y,7,y);line(17,y,21,y);}break;
    case DesktopGlyph::Archive:
        rect(3,4,18,5);rect(5,9,14,12);line(10,13,14,13);break;
    case DesktopGlyph::Rename:
        line(4,4,14,4);line(4,4,4,20);line(4,20,20,20);line(20,20,20,14);
        line(10,14,18,6);line(18,6,21,9);line(21,9,13,17);line(13,17,10,17);line(10,17,10,14);break;
    case DesktopGlyph::Sort:
        line(7,3,7,21);line(3,7,7,3);line(7,3,11,7);line(17,3,17,21);line(13,17,17,21);line(17,21,21,17);break;
    case DesktopGlyph::View:
        rect(3,4,18,13);line(7,21,17,21);break;
    case DesktopGlyph::Recovery:
        painter.drawArc(QRectF(4,4,16,16),30*16,-300*16);line(4,3,4,9);line(4,9,10,9);
        line(12,7,12,12);line(12,12,16,12);break;
    }
    painter.end();
    canvas.setDevicePixelRatio(2.0);
    return QIcon(canvas);
}
