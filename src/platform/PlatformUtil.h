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

// macOS 无 wid 面（N139），原生 Wayland 无可嵌 XID
inline bool widEmbeddingSupported() {
#ifdef Q_OS_MACOS
    return false;
#else
    return !isNativeWayland();
#endif
}

// 全屏浮窗要不要走 override-redirect：受管浮窗的几何按 strut 被约束（要给停靠面板
// 让位），只有受管会话的 xcb 需要绕开（N83 / N196）
inline bool overlaysBypassWm() { return isXcb(); }

// 退出全屏后要不要按快照补回列表 pane 宽：无框窗的浮窗重挂会让 splitter 重排左右
// pane，而 Windows 的窗口管理器不按退出前几何精确还原（其余平台会）
inline bool paneWidthNeedsRefill() {
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

// 编译期定死的平台形态（N139）：窗框的后果归后端能力，这里只留构造期必须定死的两件事。
// macOS 标题栏与边缘缩放由 AppKit 给，其余平台无框自绘
constexpr bool windowFrameIsSystemOwned() {
#ifdef Q_OS_MACOS
    return true;
#else
    return false;
#endif
}

// macOS 的 QMenuBar 就是系统全局菜单栏：不可隐藏（setVisible(false) 会连全局菜单一起清空），
// 且装配期须先填一次——同步时没有可见条目的顶层菜单会被标为隐藏，此后再也点不开
constexpr bool menuBarIsSystemOwned() {
#ifdef Q_OS_MACOS
    return true;
#else
    return false;
#endif
}

// macOS 只有 libmpv render API 一条路（N139），videoBackend 偏好与设置项无处生效
constexpr bool videoBackendSelectable() {
#ifdef Q_OS_MACOS
    return false;
#else
    return true;
#endif
}

} // namespace Platform
