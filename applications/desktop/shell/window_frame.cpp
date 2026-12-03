#include "window_frame.hpp"

#include <QGuiApplication>
#include <QPainterPath>
#include <QWidget>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

namespace desktop_frame {
bool rounded_state(Qt::WindowStates state) noexcept {
    return !state.testFlag(Qt::WindowMaximized)&&!state.testFlag(Qt::WindowFullScreen);
}

QRegion rounded_region(const QSize& size){
    if(size.isEmpty())return {};
    QPainterPath outline;
    outline.addRoundedRect(QRectF(QPointF(0.0,0.0),QSizeF(size)),corner_radius,corner_radius);
    return QRegion(outline.toFillPolygon().toPolygon());
}

void apply(QWidget& window){
    const bool rounded=rounded_state(window.windowState());
    const auto platform=QGuiApplication::platformName();
    if(platform=="offscreen"||platform=="minimal")return;
    if(!window.mask().isEmpty())window.clearMask();
#ifdef Q_OS_WIN
    if(platform=="windows"){
        // Prefer the compositor's antialiased corners and native shadow.
        // A narrow extended frame gives the frameless window a DWM boundary.
        const auto hwnd=reinterpret_cast<HWND>(window.winId());
        const auto preference=rounded?DWMWCP_ROUND:DWMWCP_DONOTROUND;
        const int inset=rounded?1:0;
        const MARGINS margins{inset,inset,inset,inset};
        const HRESULT frame_result=::DwmExtendFrameIntoClientArea(hwnd,&margins);
        const HRESULT corner_result=::DwmSetWindowAttribute(hwnd,DWMWA_WINDOW_CORNER_PREFERENCE,
            &preference,sizeof(preference));
        if(SUCCEEDED(frame_result)&&SUCCEEDED(corner_result))return;
    }
#endif
    // Legacy or unsupported compositors: clip the entire window, not just its
    // stylesheet. This fallback may not retain the native compositor shadow.
    if(rounded)window.setMask(rounded_region(window.size()));
}

void resize(QWidget& window){
    if(!window.mask().isEmpty()){
        if(rounded_state(window.windowState()))window.setMask(rounded_region(window.size()));
        else window.clearMask();
    }
}
}
