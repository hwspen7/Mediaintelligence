#include "ribbon_button.hpp"

#include <QEnterEvent>
#include <QMenu>
#include <QPainter>
#include <QPaintEvent>
#include <QFontMetrics>
#include <QFocusEvent>
#include <QMouseEvent>
#include <QCursor>

RibbonButton::RibbonButton(QWidget* parent):QToolButton(parent){
    setAttribute(Qt::WA_Hover);
    setAutoRaise(false);
    setFocusPolicy(Qt::StrongFocus);
    setProperty("role","command");
    setFixedSize(command_width,command_height);
    setIconSize(QSize(26,26));
    setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    hover_animation_.setDuration(140);
    hover_animation_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&hover_animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){
        hover_progress_=value.toReal();
        update();
    });
}

void RibbonButton::set_compact(){
    compact_=true;
    setFixedSize(90,38);
    setIconSize(QSize(18,18));
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
}

QFont RibbonButton::command_label_font() const{
    // Use logical pixels, not inherited point sizes that vary with DPI
    // and offscreen platform font defaults. Keep a single readable size.
#ifdef Q_OS_WIN
    QFont result("Segoe UI");
#else
    QFont result=font();
#endif
    result.setPixelSize(12);
    result.setWeight(QFont::Normal);
    return result;
}

QRectF RibbonButton::command_label_bounds() const{
    const QFontMetricsF metrics(command_label_font(),this);
    const QRectF logical(0,-metrics.ascent(),metrics.horizontalAdvance(text()),metrics.height());
    const auto ink=metrics.boundingRect(text());
    // Do not merge an empty ink rectangle (e.g. a missing-glyph sentinel)
    // with logical bounds. The qualification checks real glyph availability
    // separately; a valid ink box must be finite and geometrically sensible.
    if(ink.isEmpty())return logical;
    return logical.united(ink);
}

qreal RibbonButton::command_label_scale() const{
    const auto bounds=command_label_bounds();
    // Normal desktop fonts fit at their original width. Some platform
    // fallback fonts (including headless font engines) report much wider
    // glyph advances. Fit the complete run without resizing the button,
    // changing its font height, or dropping characters.
    const qreal available=qMax(0,width()-12);
    if(!qIsFinite(bounds.width())||!qIsFinite(bounds.height())||bounds.height()<=0||bounds.height()>height()-iconSize().height()-22)return 0;
    return bounds.width()>0?qMin(qreal(1),available/bounds.width()):qreal(1);
}

bool RibbonButton::command_label_fits() const{
    const auto bounds=command_label_bounds();
    const auto scale=command_label_scale();
    return scale>0&&scale<=1&&bounds.width()*scale<=width()-12+0.01&&
        bounds.height()<=height()-iconSize().height()-22+0.01;
}

void RibbonButton::animate_hover(qreal target){
    hover_animation_.stop();
    if(!isEnabled()){
        hover_progress_=0.0;
        update();
        return;
    }
    hover_animation_.setStartValue(hover_progress_);
    hover_animation_.setEndValue(target);
    hover_animation_.start();
}

void RibbonButton::enterEvent(QEnterEvent* event){
    QToolButton::enterEvent(event);
    animate_hover(1.0);
}

void RibbonButton::leaveEvent(QEvent* event){
    QToolButton::leaveEvent(event);
    animate_hover(0.0);
}

void RibbonButton::changeEvent(QEvent* event){
    QToolButton::changeEvent(event);
    if(event->type()==QEvent::EnabledChange)animate_hover(isEnabled()&&underMouse()?1.0:0.0);
}

void RibbonButton::focusInEvent(QFocusEvent* event){
    keyboard_focus_=event->reason()==Qt::TabFocusReason||event->reason()==Qt::BacktabFocusReason||event->reason()==Qt::ShortcutFocusReason;
    QToolButton::focusInEvent(event);update();
}
void RibbonButton::focusOutEvent(QFocusEvent* event){
    keyboard_focus_=false;QToolButton::focusOutEvent(event);update();
}
void RibbonButton::mousePressEvent(QMouseEvent* event){
    keyboard_focus_=false;
    QToolButton::mousePressEvent(event);
    animate_hover(rect().contains(mapFromGlobal(QCursor::pos()))?1.0:0.0);
    update();
}

void RibbonButton::paintEvent(QPaintEvent*){
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool enabled=isEnabled();
    const bool pressed=enabled&&(isDown()||(menu()&&menu()->isVisible()));
    const qreal hover=enabled?hover_progress_:0.0;
    const qreal elevation=pressed?0.0:hover;
    const QRectF face=(compact_&&height()<=24?QRectF(rect()).adjusted(1.0,1.0,-1.0,-1.0):QRectF(rect()).adjusted(3.0,3.0,-3.0,-4.0)).translated(0.0,-elevation);
    if(elevation>0.0){
        painter.setPen(Qt::NoPen);
        for(int layer=3;layer>=1;--layer){
            QColor shadow("#402526");
            shadow.setAlpha(qRound(elevation*static_cast<qreal>(5+(3-layer)*3)));
            painter.setBrush(shadow);
            const qreal spread=static_cast<qreal>(layer)*0.55;
            painter.drawRoundedRect(face.adjusted(-spread,0.0,spread,spread).translated(0.0,1.4),10.0,10.0);
        }
    }
    const auto blend=[](const QColor& from,const QColor& to,qreal amount){
        const auto channel=[amount](int a,int b){return qRound(static_cast<qreal>(a)+static_cast<qreal>(b-a)*amount);};
        return QColor(channel(from.red(),to.red()),channel(from.green(),to.green()),channel(from.blue(),to.blue()));
    };
    const QColor fill=!enabled?QColor("#f8f8f8"):pressed?QColor("#efe3e3"):blend(QColor("#ffffff"),QColor("#f8eeee"),hover);
    const QColor outline=!enabled?QColor("#eeebeb"):pressed?QColor("#cbaaaa"):blend(QColor("#ebe7e7"),QColor("#d8b9b9"),hover);
    painter.setPen(QPen(outline,1.0));
    painter.setBrush(fill);
    painter.drawRoundedRect(face,9.0,9.0);
    if(hasFocus()&&enabled&&keyboard_focus_){
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor("#9b5558"),1.0,Qt::DashLine));
        painter.drawRoundedRect(face.adjusted(2.5,2.5,-2.5,-2.5),7.0,7.0);
    }

    const int icon_width=iconSize().width();
    const int icon_height=iconSize().height();
    if(compact_){
        const int label_width=fontMetrics().horizontalAdvance(text());
        const int left=qRound(face.center().x()-static_cast<qreal>(icon_width+6+label_width)/2.0);
        icon().paint(&painter,QRect(left,qRound(face.center().y()-static_cast<qreal>(icon_height)/2.0),icon_width,icon_height),Qt::AlignCenter,enabled?QIcon::Normal:QIcon::Disabled);
        painter.setFont(font());
        painter.setPen(!enabled?QColor("#a5a1a1"):QColor("#383333"));
        painter.drawText(QRectF(left+icon_width+6,face.top(),label_width+2,face.height()),Qt::AlignVCenter|Qt::AlignLeft,text());
        return;
    }
    const QRect icon_rect(qRound(face.center().x()-static_cast<qreal>(icon_width)/2.0),
                          qRound(face.top()+7.0),icon_width,icon_height);
    icon().paint(&painter,icon_rect,Qt::AlignCenter,enabled?QIcon::Normal:QIcon::Disabled);
    painter.setFont(command_label_font());
    painter.setPen(!enabled?QColor("#a5a1a1"):pressed?QColor("#771719"):QColor("#383333"));
    const QRectF text_rect=face.adjusted(3.0,static_cast<qreal>(icon_height)+9.0,-3.0,-3.0);
    const auto bounds=command_label_bounds();
    const auto scale=command_label_scale();
    if(scale<=0)return; // Invalid font geometry is rejected by qualification.
    // Position the actual ink/logical bounds, including negative bearings.
    // The horizontal transform is a fallback only, never a layout resize.
    painter.save();
    painter.setClipRect(text_rect,Qt::IntersectClip);
    painter.translate(text_rect.center());
    painter.scale(scale,1.0);
    painter.drawText(-bounds.center(),text());
    painter.restore();
}
