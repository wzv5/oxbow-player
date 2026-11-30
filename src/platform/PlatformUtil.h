#pragma once

#include "pch.h"

#include "VideoBackend.h"

// 平台会话判据：QPA 形态、会话类型与它们对渲染后端的约束（N188）
namespace Platform {

inline bool isXcb() { return QGuiApplication::platformName() == QLatin1String("xcb"); }

inline bool isWaylandSession() {
    return qEnvironmentVariable("XDG_SESSION_TYPE") == QLatin1String("wayland") &&
           !qEnvironmentVariable("WAYLAND_DISPLAY").isEmpty();
}

inline bool isNativeWayland() {
    return QGuiApplication::platformName() == QLatin1String("wayland");
}

// xcb 会话里把 wid 嵌进 XWayland 子窗才需要 x11egl
inline bool needsX11Egl(Backend backend) {
    return backend == Backend::Wid && isXcb() && isWaylandSession();
}

} // namespace Platform
