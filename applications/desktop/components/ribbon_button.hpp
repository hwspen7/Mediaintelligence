#pragma once
#include <QToolButton>
#include <QVariantAnimation>
#include <QRectF>
#include <QFont>

// The entire surface is a standard Qt command or InstantPopup menu.
// Painting is independent of the native menu-indicator style.
class RibbonButton final : public QToolButton {
public:
    explicit RibbonButton(QWidget* parent=nullptr);
    void set_compact();
    QFont command_label_font() const;
    QRectF command_label_bounds() const;
    qreal command_label_scale() const;
    bool command_label_fits() const;
    static constexpr int command_width=76;
    static constexpr int command_height=66;
    qreal hover_progress() const noexcept { return hover_progress_; }
protected:
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void changeEvent(QEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
private:
    void animate_hover(qreal target);
    QVariantAnimation hover_animation_;
    qreal hover_progress_{};
    bool compact_{};
    bool keyboard_focus_{};
};
