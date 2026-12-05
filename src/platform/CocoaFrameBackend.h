#pragma once

#include "pch.h"

#include "platform/FrameBackend.h"

class WindowStateHost;

// macOS 窗框后端（N139）：系统提供标题栏、流量灯、圆角与缩放边；本后端只收口 mac 特有
// 机制（迷你 styleMask、置顶 level、全屏单拍与绿按钮回灌）。全屏标题栏显隐归 AppKit
class CocoaFrameBackend final : public FrameBackend {
  public:
    CocoaFrameBackend(QWidget *window, WindowStateHost *host);
    ~CocoaFrameBackend() override;

    void applyCreationFixups() override;
    bool positionAuthoritative() const override;
    void applyTopmost(bool topmost) override;
    void detach() override;
    bool nativeGestures() const override;
    bool systemOwnsChrome() const override;
    void beginSystemMove(const QPoint &globalPos) override;
    bool beginSystemResize(Qt::Edges edges, const QPoint &globalPos) override;

    PlanStep advancePlacement(PlacementPlan &plan) override;
    void refreshPlacementShell() override;

    // 绿按钮进出全屏不经产品请求路径，由这条回灌对齐到动作面
    void handleNativeFullscreenEnter();
    void handleNativeFullscreenExit();
    void handleNativeFullscreenEntered();
    void handleNativeFullscreenExited();
#ifdef OXBOW_WINTRACE
    bool placementInFlight() const override;
    int exitTimeoutCount() const override { return m_exitTimeouts; }
#endif

  private:
    // 过渡三态：不用 styleMask 当判据——"已落定在全屏"与"退场动画中"这一位都为真
    enum class SpacePhase { Idle, Entering, Exiting };
    // 过渡在途的末发去向。normalRect 取全屏前的快照：系统还原的是替代形态的矩形，不可沿用
    struct PendingPlacement {
        WindowPlacement target = WindowPlacement::Normal;
        QRect normalRect;
    };
    void applyPlacementRequest(const PlacementPlan &plan);
    // 目标形态原语（不含按快照还原的矩形）
    void applyTargetShape(WindowPlacement target);
    // 迷你壳：styleMask 原地切 Borderless / 恢复 titled
    void applyShell(bool titled);
    void applyMiniSize();
    // 进场过渡里起手会被收尾顶掉，须等 DidEnter 收尾
    void beginExit();
    void armPendingWatchdog();
    void finishExit(bool timedOut);
    // 清待办与作废在挂的超时是一件事：只清不作废，旧定时器会落到下一次待办上
    void dropPending();
    SpacePhase m_phase = SpacePhase::Idle;
    std::optional<PendingPlacement> m_pending; // 末发为准
    quint64 m_watchdogToken = 0;
#ifdef OXBOW_WINTRACE
    int m_exitTimeouts = 0;
#endif
    bool m_miniShell = false;
    QWidget *m_window;
    WindowStateHost *m_host;
    void *m_observer = nullptr; // ObjC 观察者的不透明持有
};
