#pragma once

#include "pch.h"

// N227：控制行按钮与音量行静音钮的 macOS 原生样式自绘。QMacStyle 对高度不等于
// 原生缺省（32）的按钮按 Button_SquareButton 绘制并上下各收 4.5px，对带悬停 /
// 按下态的工具按钮直接画方形 bezel，可见面脱离控件矩形；其余基样式本就整块
// 矩形绘制，故仅在 macOS 原生基样式下自绘，其余走基类。
class ControlBarButton : public QPushButton {
  public:
    explicit ControlBarButton(QWidget *parent = nullptr) : QPushButton(parent) {
        // macOS 样式按可见面折算布局 item，定尺寸按钮越界后被 effectiveMargins
        // 吃掉行底距；本类自绘整块矩形无外溢，按部件矩形算 item；其余基样式恒等
        setAttribute(Qt::WA_LayoutUsesWidgetRect);
    }

  protected:
    void paintEvent(QPaintEvent *event) override;
    // 悬停只服务自绘刷新：基类绘制路径的悬停重画由样式自身负责
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
};

// N227：音量行静音钮（24×24、autoRaise），成因同 ControlBarButton 的工具按钮
// 分支；macOS 自绘保留扁平常态，常态只画图标，悬停 / 按下 / 选中才显方形面
class MuteButton : public QToolButton {
  public:
    explicit MuteButton(QWidget *parent = nullptr) : QToolButton(parent) {
        // 同 ControlBarButton：按部件矩形算布局 item
        setAttribute(Qt::WA_LayoutUsesWidgetRect);
    }

  protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
};
