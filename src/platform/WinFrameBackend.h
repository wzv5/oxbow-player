#pragma once

#include "pch.h"

#include "platform/FrameBackend.h"

class WindowStateHost;
class WindowTitleBar;
class WinFrameBackendMessages;

// Windows 窗框后端。任务栏壳与 rcNormal 记账在本后端内收口，主窗不直呼；形态转移
// 全程同步落定，advancePlacement 一次调用内跑完全序列。
class WinFrameBackend final : public FrameBackend {
  public:
    WinFrameBackend(QWidget *window, WindowTitleBar *titleBar, WindowStateHost *host);
    ~WinFrameBackend() override;

    void applyCreationFixups() override;
    void setRounded(bool rounded) override;
    bool roundedCorners() const override;
    void showSystemMenu(const QPoint &globalPos) override;
    QRect normalPlacementRect() const override;
    bool geometrySettlesAsynchronously() const override;
    void applyTopmost(bool topmost) override;
    bool handleMessage(void *message, qintptr *result) override;
    void clearDragAnchors() override;
    void detach() override;
    bool nativeGestures() const override;
    void beginSystemMove(const QPoint &globalPos) override;
    void beginSystemResize(Qt::Edges edges, const QPoint &globalPos) override;

    PlanStep advancePlacement(PlacementPlan &plan) override;

  private:
    // 计划的幂等原语（同步落定：advancePlacement 内顺序执行，去向与来源一律由 plan 推出）
    void enterFullscreen(const PlacementPlan &plan);
    void exitFullscreen(PlacementPlan &plan);
    void ensureMaximized(PlacementPlan &plan);
    void ensureMiniShell(PlacementPlan &plan);
    void ensureMiniRect();
    // 直发 SetWindowPos 落矩形：绕过 Qt 按窗口态的钳制，不切窗口态、不动 rcNormal
    void ensurePlacementRect(const QRect &rect);
    // 全屏期去框的还原（样式写后原地刷 NC）
    void restoreFullscreenFrame();

    QWidget *m_window;
    WindowStateHost *m_host;
    // DWM 圆角是否生效
    bool m_rounded = false;
    // 全屏期是否临时去掉窗口框
    bool m_fullscreenFrameless = false;
    std::unique_ptr<WinFrameBackendMessages> m_messages;
};
