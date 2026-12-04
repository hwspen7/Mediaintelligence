#pragma once
#include <QRegion>
#include <QSize>
#include <Qt>

class QWidget;

namespace desktop_frame {
inline constexpr int corner_radius=8;

bool rounded_state(Qt::WindowStates state) noexcept;
QRegion rounded_region(const QSize& size);
void apply(QWidget& window);
void resize(QWidget& window);
}
