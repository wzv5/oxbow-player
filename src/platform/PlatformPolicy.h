#pragma once

#include "pch.h"

#include "VideoBackend.h"

// 平台与后端选型判据（N188）
namespace Platform {

inline constexpr bool kOpenGLCompiled =
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    true;
#else
    false;
#endif

bool isXcb();
bool isWaylandSession();
bool isNativeWayland();

// xcb 会话里把 wid 嵌进 XWayland 子窗才需要 x11egl
bool needsX11Egl(Backend backend);

// 构造 QApplication 前选 QPA；返回非空串为决策日志
QString selectQpaPlatform(BackendChoice choice);

// 构造 QApplication 后解析后端；nullopt 表示无可用后端
std::optional<Backend> resolveBackend(BackendChoice choice);

} // namespace Platform
