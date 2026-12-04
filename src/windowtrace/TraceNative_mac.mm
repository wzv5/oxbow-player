#include "pch.h"

#include "TraceNative.h"

#import <AppKit/AppKit.h>

// N197：mac 侧原生面。窗口的交互 resize 提案握在 NSWindowDelegate 的
// windowWillResize:toSize: 里，那是 Qt 自己的代理，记录器不能替换也不该包裹；
// NSEvent 侧只剩鼠标，而 Qt 事件面已经覆盖——所以这里不产事件行，只给探针。
// zoom 标志是 AppKit 的派生状态（换式样、挪窗都会变），只作落定时刻的旁证，
// 不参与形态判定本身。
namespace TraceNative {

void install(EventHandler handler) { Q_UNUSED(handler); }

void uninstall() {}

TraceNativeSnapshot probe(quintptr window) {
    TraceNativeSnapshot snap;
    if (!window)
        return snap;
    NSView *view = (__bridge NSView *)(reinterpret_cast<void *>(window));
    NSWindow *nsw = [view window];
    if (!nsw)
        return snap;
    snap.valid = true;
    snap.zoomed = [nsw isZoomed] ? 1 : 0;
    return snap;
}

} // namespace TraceNative
