#pragma once

#include "pch.h"

#include "platform/FrameBackend.h"

// 原生 Wayland 窗框后端：只用 Qt 公开 API。xdg_toplevel 无坐标字段与堆叠位（置顶、跳
// 任务栏同无协议），窗口交互只能走状态请求与系统手势，故基类默认（空实现 / 假 / 空矩形）
// 就是本平台的正确行为——将来出现面向普通客户端的置顶协议时，覆写 applyTopmost 是唯一
// 接入点。
class WaylandFrameBackend final : public FrameBackend {
  public:
    explicit WaylandFrameBackend(QWidget *window);

    bool restoreGeometryDeferred() const override;
    bool positionAuthoritative() const override;
    bool nativeGestures() const override;
    void beginSystemMove(const QPoint &globalPos) override;
    void beginSystemResize(Qt::Edges edges, const QPoint &globalPos) override;
    void enterMiniShell(bool fromMaximized) override;

  private:
    QWidget *m_window;
};
