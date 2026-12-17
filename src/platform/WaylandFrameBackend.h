#pragma once

#include "pch.h"

#include "ui/MiniAspectTracker.h"

#include "platform/FrameBackend.h"

class WindowStateHost;

// 原生 Wayland 窗框后端：只用 Qt 公开 API。xdg_toplevel 无坐标字段与堆叠位（置顶、
// 跳任务栏亦无协议），故基类默认（空实现 / 假 / 空矩形 / 纯 Qt 动词）即本平台正确行为；
// 将来出现面向普通客户端的置顶协议时，覆写 applyTopmost 是唯一接入点。
// 构造收 WindowStateHost：最大化态不接缩放等判据读产品形态，不读 Qt 记账。与基类默认的
// 差异都是能力位：还原矩形不交合成器记忆，计划首拍复位小窗保比观察。
class WaylandFrameBackend final : public FrameBackend {
  public:
    WaylandFrameBackend(QWidget *window, WindowStateHost *host);

    bool geometrySettlesAsynchronously() const override;
    bool positionAuthoritative() const override;
    bool supportsTopmost() const override;
    bool nativeGestures() const override;
    bool trustsWmRestoreMemory() const override;
    void beginSystemMove(const QPoint &globalPos) override;
    bool beginSystemResize(Qt::Edges edges, const QPoint &globalPos) override;
    void beginPlacementPlan(const PlacementPlan &plan) override;

    QSize miniAspectSize(const QSize &proposal, double ratio) override;
    void expectMiniResize(const QSize &target) override;
    void noteMiniResize(const QSize &actual) override;

  private:
    MiniAspectTracker m_miniAspect;
};
