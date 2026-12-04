#pragma once

#include "pch.h"

#include "ui/MiniAspectTracker.h"

#include "platform/FrameBackend.h"

class WindowStateHost;

// 原生 Wayland 窗框后端：只用 Qt 公开 API。xdg_toplevel 无坐标字段与堆叠位（置顶、
// 跳任务栏同无协议），窗口交互只能走状态请求与系统手势，故基类默认（空实现 / 假 /
// 空矩形）就是本平台的正确行为——将来出现面向普通客户端的置顶协议时，覆写
// applyTopmost 是唯一接入点。
// 持小窗保比追踪器；构造收 WindowStateHost 以读产品形态（最大化态不接缩放等判据不
// 读 Qt 记账）。计划阶段判据一律按“目标态已到达”写。
class WaylandFrameBackend final : public FrameBackend {
  public:
    WaylandFrameBackend(QWidget *window, WindowStateHost *host);

    bool geometrySettlesAsynchronously() const override;
    bool positionAuthoritative() const override;
    bool supportsTopmost() const override;
    bool nativeGestures() const override;
    void beginSystemMove(const QPoint &globalPos) override;
    bool beginSystemResize(Qt::Edges edges, const QPoint &globalPos) override;

    bool placementReadyToAdvance(const PlacementPlan &plan, bool spontaneous) const override;
    PlanStep advancePlacement(PlacementPlan &plan) override;

    QSize miniAspectSize(const QSize &proposal, double ratio) override;
    void expectMiniResize(const QSize &target) override;
    void noteMiniResize(const QSize &actual) override;

  private:
    // 计划的两拍（configure 异步，等几何的拍只由自发回灌驱动）
    PlanStep requestPlacement(PlacementPlan &plan);
    PlanStep settlePlacement(PlacementPlan &plan);
    // 计划的幂等原语
    void ensureFullscreen(bool fullscreen);
    void ensureMaximized(bool maximized);
    void ensurePlacementRect(const QRect &rect);
    void ensureMiniRect();

    QWidget *m_window;
    WindowStateHost *m_host;
    MiniAspectTracker m_miniAspect;
};
