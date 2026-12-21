#include "pch.h"

#include "ControlBarButton.h"

#include "AppearanceManager.h"

namespace {

// 归一化代理保留基样式名；QStyleFactory 产出的样式名小写（"macos"）
bool macNativeStyleActive() {
    return QApplication::style()->objectName().compare(QLatin1String("macos"),
                                                       Qt::CaseInsensitive) == 0;
}

// 在整块控件矩形内自绘圆角底、1px 描边与居中图标；颜色绘制期现取调色板、
// 不用样式表，切换样式 / 配色即时跟随。flatAtRest 为 autoRaise 的扁平常态：
// 常态只画图标，悬停 / 按下 / 选中才显面
void paintMacSquareFace(QAbstractButton *btn, QPainter &p, bool flatAtRest) {
    const QPalette pal = btn->palette();
    const bool checked = btn->isChecked();
    const bool pressed = btn->isDown();
    const bool hovered = btn->underMouse();
    const bool enabled = btn->isEnabled();

    // 按下在选中 / 悬停底色上再加深，选中态也要保留按下反馈
    if (!(flatAtRest && !checked && !hovered && !pressed)) {
        QColor bg = pal.color(QPalette::Button);
        if (checked)
            bg = pal.color(QPalette::Highlight);
        else if (hovered)
            bg = AppearanceManager::titleBarButtonHoverBackground(pal);
        if (pressed)
            bg = bg.darker(130);
        if (!enabled)
            p.setOpacity(0.4);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(pal.color(QPalette::Mid), 1));
        p.setBrush(bg);
        p.drawRoundedRect(QRectF(btn->rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        if (!enabled)
            p.setOpacity(1.0);
    }

    // On 态图标配套 HighlightedText 着色，才压得住勾选底色；禁用态弱化走
    // QIcon::Disabled，与基类绘制同出口
    const QIcon::State state = checked ? QIcon::On : QIcon::Off;
    const QSize isz = btn->iconSize();
    const QRect iconRect(
        QPoint((btn->width() - isz.width()) / 2, (btn->height() - isz.height()) / 2), isz);
    btn->icon().paint(&p, iconRect, Qt::AlignCenter, enabled ? QIcon::Normal : QIcon::Disabled,
                      state);
}

} // namespace

void ControlBarButton::paintEvent(QPaintEvent *event) {
    if (macNativeStyleActive()) {
        QPainter p(this);
        paintMacSquareFace(this, p, /*flatAtRest=*/false);
    } else {
        QPushButton::paintEvent(event);
    }
}

void ControlBarButton::enterEvent(QEnterEvent *event) {
    QPushButton::enterEvent(event);
    if (macNativeStyleActive())
        update();
}

void ControlBarButton::leaveEvent(QEvent *event) {
    QPushButton::leaveEvent(event);
    if (macNativeStyleActive())
        update();
}

void MuteButton::paintEvent(QPaintEvent *event) {
    if (macNativeStyleActive()) {
        QPainter p(this);
        paintMacSquareFace(this, p, /*flatAtRest=*/true);
    } else {
        QToolButton::paintEvent(event);
    }
}

void MuteButton::enterEvent(QEnterEvent *event) {
    QToolButton::enterEvent(event);
    if (macNativeStyleActive())
        update();
}

void MuteButton::leaveEvent(QEvent *event) {
    QToolButton::leaveEvent(event);
    if (macNativeStyleActive())
        update();
}
