#pragma once

#include "pch.h"

#include "platform/FrameBackend.h"
#include "platform/PlatformUtil.h"

#ifdef Q_OS_WIN
#include "platform/WinFrameBackend.h"
#else
#include "platform/WaylandFrameBackend.h"
#include "platform/X11FrameBackend.h"
#endif

class WindowStateHost;
class WindowTitleBar;

inline std::unique_ptr<FrameBackend> createFrameBackend(QWidget *window, WindowTitleBar *titleBar,
                                                        WindowStateHost *host) {
#ifdef Q_OS_WIN
    return std::make_unique<WinFrameBackend>(window, titleBar, host);
#else
    Q_UNUSED(titleBar);
    // 原生 Wayland 优先判：显式 QT_QPA_PLATFORM=xcb 的 XWayland 仍走 X11 后端
    if (Platform::isNativeWayland())
        return std::make_unique<WaylandFrameBackend>(window, host);
    if (!Platform::isXcb())
        return std::make_unique<FrameBackend>();
    return std::make_unique<X11FrameBackend>(window, host);
#endif
}
