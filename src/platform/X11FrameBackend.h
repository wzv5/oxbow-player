#pragma once

#include "pch.h"

#include "platform/FrameBackend.h"

class WindowStateHost;

// xcb 窗框后端。只覆写有平台差异的两组动词：EWMH 直发全屏与小窗壳（skip-taskbar
// 直发）；是否直发的机制缓存归动词私有，步骤表与判据不知情。
class X11FrameBackend final : public FrameBackend {
  public:
    X11FrameBackend(QWidget *window, WindowStateHost *host);

    void applyTopmost(bool topmost) override;
    bool geometrySettlesAsynchronously() const override;
    bool nativeGestures() const override;
    void beginSystemMove(const QPoint &globalPos) override;
    bool beginSystemResize(Qt::Edges edges, const QPoint &globalPos) override;

  protected:
    void applyFullscreenOn(const PlacementPlan &plan) override;
    void applyFullscreenOff(const PlacementPlan &plan) override;
    void applyMiniShellOn(const PlacementPlan &plan) override;
    void applyMiniShellOff(const PlacementPlan &plan) override;

  private:
    void ensureFullscreen(bool fullscreen);

    // 置真 = 本轮全屏走 EWMH 直发（不进 Qt 的 WindowFullScreen 状态机），Qt 侧全程记
    // 最大化；撤直发全屏时清位
    bool m_fsStateDirect = false;
};
