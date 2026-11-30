#pragma once

#include "pch.h"

// N193：原生层读数的零依赖交换面。平台头（windows.h / xcb）只出现在两个平台 TU 里，
// 记录器只见本文件——它不长在任意平台的 API 上。
struct TraceNativeEvent {
    enum Kind { None, PositionChanging, Sizing, SizeChanged, Activate, Configure, Property };
    Kind kind = None;
    quintptr window = 0; // 事件所属窗口，与主窗 winId 比对
    QRect rawRect;       // 系统给的提案矩形（Sizing / PositionChanging 有效）
    int resizeEdges = 0; // WM_SIZING 的 wParam 拖边位（1..8），其余 0
};

struct TraceNativeSnapshot {
    struct NetWmState {
        int mask = -1; // -1 未知；1 maximized_vert，2 maximized_horz，4 fullscreen
    } netWmState;
    bool valid = false;
    int zoomed = -1;
    int showCmd = -1;
    QRect rcNormal;
    QRect frameExtent;
};

// 安装 / 卸载原生事件过滤器；handler 在原生分发线程（即 GUI 线程）里被调用。
// 归一口径：handler 内不得读平台属性（xcb 侧同步取属性会插队改时序），
// 记录器只把事件入队，读数留到下一次拍边界。
namespace TraceNative {

using EventHandler = std::function<void(const TraceNativeEvent &)>;

void install(EventHandler handler);
void uninstall();
TraceNativeSnapshot probe(quintptr window);

} // namespace TraceNative
