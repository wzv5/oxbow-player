#include "pch.h"

#include "TraceNative.h"

// N193：Windows 侧原生事件源与探针。只有锚定主窗的几种消息上抛（提案矩形与拖边
// 位是 N191 小窗保比问题在系统侧的原始输入），其余一律 false 放行——记录器不改
// 被测行为，也不吞任何消息。
namespace {

class WinTraceFilter : public QAbstractNativeEventFilter {
  public:
    TraceNative::EventHandler handler;

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *) override {
        if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG")
            return false;
        const MSG *msg = static_cast<const MSG *>(message);
        TraceNativeEvent ev;
        ev.window = quintptr(msg->hwnd);
        switch (msg->message) {
        case WM_SIZING: {
            const RECT *r = reinterpret_cast<const RECT *>(msg->lParam);
            if (!r)
                return false;
            ev.kind = TraceNativeEvent::Sizing;
            ev.rawRect = QRect(r->left, r->top, r->right - r->left, r->bottom - r->top);
            ev.resizeEdges = int(msg->wParam);
            break;
        }
        case WM_WINDOWPOSCHANGING: {
            const WINDOWPOS *pos = reinterpret_cast<const WINDOWPOS *>(msg->lParam);
            if (!pos)
                return false;
            ev.kind = TraceNativeEvent::PositionChanging;
            ev.rawRect = QRect(pos->x, pos->y, pos->cx, pos->cy);
            break;
        }
        case WM_SIZE:
            ev.kind = TraceNativeEvent::SizeChanged;
            break;
        case WM_ACTIVATE:
            ev.kind = TraceNativeEvent::Activate;
            break;
        default:
            return false;
        }
        if (handler)
            handler(ev);
        return false;
    }
};

WinTraceFilter *g_filter = nullptr;

} // namespace

namespace TraceNative {

void install(EventHandler handler) {
    if (g_filter)
        return;
    g_filter = new WinTraceFilter;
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
    HWND hwnd = reinterpret_cast<HWND>(window);
    if (!hwnd || !IsWindow(hwnd))
        return snap;
    snap.valid = true;
    snap.zoomed = IsZoomed(hwnd) ? 1 : 0;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (GetWindowPlacement(hwnd, &wp)) {
        snap.showCmd = int(wp.showCmd);
        snap.rcNormal = QRect(wp.rcNormalPosition.left, wp.rcNormalPosition.top,
                              wp.rcNormalPosition.right - wp.rcNormalPosition.left,
                              wp.rcNormalPosition.bottom - wp.rcNormalPosition.top);
    }
    return snap;
}

} // namespace TraceNative
