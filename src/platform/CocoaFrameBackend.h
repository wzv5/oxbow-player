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

  private:
    void applyPlacementRequest(const PlacementPlan &plan);
    // 迷你壳：styleMask 原地切 Borderless / 恢复 titled
    void applyShell(bool titled);
    bool m_miniShell = false;
    QWidget *m_window;
    WindowStateHost *m_host;
    void *m_observer = nullptr; // ObjC 观察者的不透明持有
};
