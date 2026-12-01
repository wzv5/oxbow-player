#pragma once

#include "pch.h"

#include "platform/FrameBackend.h"

class WindowStateHost;

// xcb 窗框后端。全屏是否走 EWMH 直发的机制缓存归本后端；计划阶段只有两档：请求已
// 发出与回灌落定后收口。
class X11FrameBackend final : public FrameBackend {
  public:
    X11FrameBackend(QWidget *window, WindowStateHost *host);

    void applyTopmost(bool topmost) override;
    bool geometrySettlesAsynchronously() const override;
    bool nativeGestures() const override;
    void beginSystemMove(const QPoint &globalPos) override;
    void beginSystemResize(Qt::Edges edges, const QPoint &globalPos) override;

    bool placementReadyToAdvance(const PlacementPlan &plan, bool spontaneous) const override;
    PlanStep advancePlacement(PlacementPlan &plan) override;

  private:
    // 计划的两拍（只在 advancePlacement 内调用，原语重发无副作用）
    PlanStep requestPlacement(PlacementPlan &plan);
    PlanStep settlePlacement(PlacementPlan &plan);
    // 计划的幂等原语
    void ensureFullscreen(bool fullscreen);
    void ensureMaximized(bool maximized);
    void ensureMiniShell(bool mini);
    void ensurePlacementRect(const QRect &rect);
    void ensureMiniRect();

    QWidget *m_window;
    WindowStateHost *m_host;
    // 置真 ⟹ 本轮全屏走 EWMH 直发（不进 Qt 的 WindowFullScreen 状态机）：Qt 侧窗口态
    // 全程记作最大化，全屏真相只在产品形态；退出侧据此对称收口
    bool m_fsStateDirect = false;
};
