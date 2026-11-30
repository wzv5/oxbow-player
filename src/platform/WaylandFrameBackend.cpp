#include "pch.h"

#include "platform/WaylandFrameBackend.h"

WaylandFrameBackend::WaylandFrameBackend(QWidget *window) : m_window(window) {}

// configure 异步抵达，几何落定判据须等待
bool WaylandFrameBackend::restoreGeometryDeferred() const { return true; }

// 顶层位置由合成器独占：程序性 move 只改 Qt 记账，位置读数活在假空间
bool WaylandFrameBackend::positionAuthoritative() const { return false; }

// 含小窗在内的全部形态都用系统手势（自驱动环路在原生 Wayland 永不进入）
bool WaylandFrameBackend::nativeGestures() const { return true; }

// 坐标实参无用：请求按 grab serial 发，合成器自知指针位
void WaylandFrameBackend::beginSystemMove(const QPoint &) {
    if (QWindow *handle = m_window->windowHandle())
        handle->startSystemMove();
}

void WaylandFrameBackend::beginSystemResize(Qt::Edges edges, const QPoint &) {
    if (m_window->isMaximized())
        return; // 最大化态不接缩放
    if (QWindow *handle = m_window->windowHandle())
        handle->startSystemResize(edges);
}

// 撤最大化须先于几何下发
void WaylandFrameBackend::enterMiniShell(bool fromMaximized) {
    if (fromMaximized)
        m_window->setWindowState(Qt::WindowNoState);
}
