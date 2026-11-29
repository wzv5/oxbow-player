#include "pch.h"

#include <mpv/client.h>

#include "WidVideoSurface.h"

WidVideoSurface::WidVideoSurface(QWidget *parent) : VideoSurface(parent) {
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_DontCreateNativeAncestors);
}

WId WidVideoSurface::nativeHandle() const { return winId(); }

bool WidVideoSurface::attach(mpv_handle *handle, WId nativeHandle) {
    qint64 wid = static_cast<qint64>(nativeHandle);
    return mpv_set_property(handle, "wid", MPV_FORMAT_INT64, &wid) >= 0;
}
