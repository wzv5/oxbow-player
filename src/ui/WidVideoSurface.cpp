#include "pch.h"

#include <mpv/client.h>

#include "WidVideoSurface.h"

WidVideoSurface::WidVideoSurface(QWidget *parent) : VideoSurface(parent) {
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_DontCreateNativeAncestors);
}

WId WidVideoSurface::nativeHandle() const { return winId(); }

bool WidVideoSurface::attach(mpv_handle *handle, WId nativeHandle) {
#if defined(Q_OS_WIN)
    // Qt 给原生子窗都带 WS_CLIPCHILDREN，backingstore 的 BitBlt 被裁掉 mpv VO 子窗
    // 覆盖的那块，重定向表面里它下面一直是陈旧像素；VO 子窗一藏/一拆就露出来（闪/拖影）。
    // 去掉该风格，让 Qt 连同子窗覆盖区一起画黑，露出时是当前尺寸的底色（N243）
    HWND hwnd = reinterpret_cast<HWND>(nativeHandle);
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (style & WS_CLIPCHILDREN)
        SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~WS_CLIPCHILDREN);
#endif
    qint64 wid = static_cast<qint64>(nativeHandle);
    return mpv_set_property(handle, "wid", MPV_FORMAT_INT64, &wid) >= 0;
}
