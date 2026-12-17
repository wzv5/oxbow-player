#include "pch.h"

#include "platform/WaylandFrameBackend.h"

WaylandFrameBackend::WaylandFrameBackend(QWidget *window, WindowStateHost *host)
    : FrameBackend(window, host) {}

// configure 异步抵达，形态转移的几何分拍落定
bool WaylandFrameBackend::geometrySettlesAsynchronously() const { return true; }

// 顶层位置由合成器独占：程序性 move 只改 Qt 记账，位置读数活在假空间
bool WaylandFrameBackend::positionAuthoritative() const { return false; }

// xdg_toplevel 无置顶协议
bool WaylandFrameBackend::supportsTopmost() const { return false; }

// 还原记忆不可信：不预写普通尺寸（进最大化那一拍的尺寸增长是小窗位置漂移的来源），
// 最大化退普通在落定后补写
bool WaylandFrameBackend::trustsWmRestoreMemory() const { return false; }

// 含小窗在内的全部形态都用系统手势（自驱动环路在原生 Wayland 永不进入）
bool WaylandFrameBackend::nativeGestures() const { return true; }

// 坐标实参无用：请求按 grab serial 发，合成器自知指针位
void WaylandFrameBackend::beginSystemMove(const QPoint &) {
    if (QWindow *handle = m_window->windowHandle())
        handle->startSystemMove();
}

bool WaylandFrameBackend::beginSystemResize(Qt::Edges edges, const QPoint &) {
    // 最大化态不接缩放（Qt 记账会被几何写清位，不作依据）
    if (m_host->placement() == WindowPlacement::Maximized)
        return true;
    if (QWindow *handle = m_window->windowHandle())
        handle->startSystemResize(edges);
    return true;
}

// 跨越小窗边界即作废保比观察：进入时从零起步，离开（含与全屏互切）时不留旧基准
void WaylandFrameBackend::beginPlacementPlan(const PlacementPlan &plan) {
    if (plan.to == WindowPlacement::Mini || plan.from == WindowPlacement::Mini)
        m_miniAspect.reset();
}

QSize WaylandFrameBackend::miniAspectSize(const QSize &proposal, double ratio) {
    // 只改尺寸：摆位归合成器（提案未经修正即驱动轴基准）
    m_miniAspect.noteSystemProposal(proposal);
    return m_miniAspect.targetFor(proposal, ratio, App::miniMinWidth());
}

void WaylandFrameBackend::expectMiniResize(const QSize &target) {
    m_miniAspect.expectWrite(target);
}

void WaylandFrameBackend::noteMiniResize(const QSize &actual) { m_miniAspect.noteWrite(actual); }
