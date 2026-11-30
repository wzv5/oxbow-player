#include "pch.h"

#include "TraceNative.h"

#include "platform/PlatformUtil.h"
#include "platform/X11Util.h"

#include <xcb/xcb.h>

// N193：Linux 侧原生事件源。只认两件事：本窗口的 configure（合成器改了几何）与
// 本窗口的属性变更（_NET_WM_STATE / _NET_FRAME_EXTENTS 该重读了）。属性只在
// 探针里读、不在回调里读——回调里同步取属性会插队改被测时序。
namespace {

class XcbTraceFilter : public QAbstractNativeEventFilter {
  public:
    TraceNative::EventHandler handler;

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *) override {
        if (eventType != "xcb")
            return false;
        const xcb_generic_event_t *event = static_cast<const xcb_generic_event_t *>(message);
        if (!event)
            return false;
        const quint8 type = quint8(event->response_type & ~0x80);
        TraceNativeEvent ev;
        if (type == XCB_CONFIGURE_NOTIFY) {
            const auto *cfg = reinterpret_cast<const xcb_configure_notify_event_t *>(event);
            ev.kind = TraceNativeEvent::Configure;
            ev.window = quintptr(cfg->event);
            ev.rawRect = QRect(int(cfg->x), int(cfg->y), int(cfg->width), int(cfg->height));
        } else if (type == XCB_PROPERTY_NOTIFY) {
            const auto *prop = reinterpret_cast<const xcb_property_notify_event_t *>(event);
            ev.kind = TraceNativeEvent::Property;
            ev.window = quintptr(prop->window);
        } else {
            return false;
        }
        if (handler)
            handler(ev);
        return false;
    }
};

XcbTraceFilter *g_filter = nullptr;

} // namespace

namespace TraceNative {

void install(EventHandler handler) {
    if (g_filter)
        return;
    g_filter = new XcbTraceFilter;
    g_filter->handler = std::move(handler);
    QCoreApplication::instance()->installNativeEventFilter(g_filter);
}

void uninstall() {
    if (!g_filter)
        return;
    QCoreApplication::instance()->removeNativeEventFilter(g_filter);
    delete g_filter;
    g_filter = nullptr;
}

TraceNativeSnapshot probe(quintptr window) {
    TraceNativeSnapshot snap;
    // 原生 Wayland 没有全局位置、没有装饰、也没有 EWMH——这三样留空，不是读失败
    if (Platform::isNativeWayland() || !window)
        return snap;
    snap.valid = true;
    snap.netWmState.mask = netWmStateMask(window);
    snap.frameExtent = frameExtents(window);
    return snap;
}

} // namespace TraceNative
