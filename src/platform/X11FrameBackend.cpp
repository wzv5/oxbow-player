#include "pch.h"

#include "platform/X11FrameBackend.h"

#include "Constants.h"
#include "WindowStateHost.h"
#include "platform/X11Util.h"
#include "ui/FrameMetrics.h"

#include <xcb/xcb.h>

namespace {

// _NET_WM_MOVERESIZE 方向码：0-7 缩放、8 移动
int x11MoveResizeDirection(Qt::Edges edges) {
    if (edges == (Qt::TopEdge | Qt::LeftEdge))
        return 0;
    if (edges == Qt::TopEdge)
        return 1;
    if (edges == (Qt::TopEdge | Qt::RightEdge))
        return 2;
    if (edges == Qt::RightEdge)
        return 3;
    if (edges == (Qt::RightEdge | Qt::BottomEdge))
        return 4;
    if (edges == Qt::BottomEdge)
        return 5;
    if (edges == (Qt::BottomEdge | Qt::LeftEdge))
        return 6;
    if (edges == Qt::LeftEdge)
        return 7;
    return 8;
}

// Qt 的 xcb 连接：grab 与按下态都挂在它上面，X11Util 那条自建连接碰不到
xcb_connection_t *qtXcbConnection() {
    auto *app = qApp->nativeInterface<QNativeInterface::QX11Application>();
    return app ? app->connection() : nullptr;
}

// EWMH 要求客户端发送 _NET_WM_MOVERESIZE 之前放掉所有 grab。这条按键隐式 grab 属于
// Qt 的 xcb 连接，只能从那条连接放。真 X 服务下窗口管理器要先抓到指针才能起交互，
// 撞上这条 grab 就退避到按钮松开之后；XWayland 由合成器接管指针，这一步等于空操作
void releasePointerForWm(xcb_connection_t *conn) {
    if (!conn)
        return;
    xcb_ungrab_pointer(conn, XCB_CURRENT_TIME);
    xcb_flush(conn);
}

// 交互移动 / 缩放期间指针归窗口管理器，客户端收不到 ButtonRelease。Qt 的 xcb 实现把
// “按下时那个窗”记在连接上，收不到松开就一直挂着，此后按位置的指针派发一律被它挡掉
// （qxcbwindow.cpp handleEnterNotifyEvent 的 mousePressWindow 判据）——表现是拖动结束
// 后整个窗口不再响应悬停、按钮不变色，直到下一次点击。这里给自己补一条松开事件：只
// 投给本窗、不经 X 服务仲裁，Qt 收到即把按下态收掉，grab 结束时系统照常补发进入
void dischargePressForWm(xcb_connection_t *conn, xcb_window_t window) {
    if (!conn)
        return;
    xcb_query_pointer_reply_t *pointer =
        xcb_query_pointer_reply(conn, xcb_query_pointer(conn, window), nullptr);
    xcb_button_release_event_t event{};
    event.response_type = XCB_BUTTON_RELEASE;
    event.detail = XCB_BUTTON_INDEX_1;
    event.time = XCB_CURRENT_TIME;
    event.root = pointer ? pointer->root : window;
    event.event = window;
    event.child = XCB_NONE;
    event.root_x = pointer ? pointer->root_x : 0;
    event.root_y = pointer ? pointer->root_y : 0;
    event.event_x = pointer ? pointer->win_x : 0;
    event.event_y = pointer ? pointer->win_y : 0;
    event.state = 0;
    event.same_screen = 1;
    xcb_send_event(conn, false, window, 0, reinterpret_cast<const char *>(&event));
    xcb_flush(conn);
    free(pointer);
}

// 计划推进的私有阶段号（请求已发出 / 回灌落定后收口）
enum X11Stage { kRequest = 0, kSettle = 1 };

} // namespace

X11FrameBackend::X11FrameBackend(QWidget *window, WindowStateHost *host)
    : m_window(window), m_host(host) {}

void X11FrameBackend::applyTopmost(bool topmost) { setWindowAboveEwmh(m_window->winId(), topmost); }

// 窗口态转移分两拍抵达，中间帧几何不可信
bool X11FrameBackend::geometrySettlesAsynchronously() const { return true; }

bool X11FrameBackend::nativeGestures() const {
    // 普通态交窗口管理器，迷你态自驱动
    return !m_host->mini();
}

void X11FrameBackend::beginSystemMove(const QPoint &globalPos) {
    xcb_connection_t *conn = qtXcbConnection();
    releasePointerForWm(conn);
    // mutter 对窗内坐标只认左上角
    const qreal dpr = m_window->devicePixelRatioF();
    sendMoveResizeEwmh(m_window->winId(), qRound(globalPos.x() * dpr), qRound(globalPos.y() * dpr),
                       8);
    dischargePressForWm(conn, xcb_window_t(m_window->winId()));
}

bool X11FrameBackend::beginSystemResize(Qt::Edges edges, const QPoint &globalPos) {
    // 最大化态不接缩放
    if (m_host->placement() == WindowPlacement::Maximized)
        return true;
    xcb_connection_t *conn = qtXcbConnection();
    releasePointerForWm(conn);
    // 缩放坐标须投影到窗口外边界
    const QRect g = m_window->geometry();
    QPoint root = globalPos;
    if (edges & Qt::LeftEdge)
        root.setX(g.left());
    if (edges & Qt::RightEdge)
        root.setX(g.right());
    if (edges & Qt::TopEdge)
        root.setY(g.top());
    if (edges & Qt::BottomEdge)
        root.setY(g.bottom());
    const qreal dpr = m_window->devicePixelRatioF();
    sendMoveResizeEwmh(m_window->winId(), qRound(root.x() * dpr), qRound(root.y() * dpr),
                       x11MoveResizeDirection(edges));
    dischargePressForWm(conn, xcb_window_t(m_window->winId()));
    return true;
}

bool X11FrameBackend::placementReadyToAdvance(const PlacementPlan &plan, bool spontaneous) const {
    // 两拍平台的兑现必须由自发 configure 回灌驱动：同帧写几何会被中间帧钉歪
    if (plan.stage != kSettle || !spontaneous)
        return false;
    const Qt::WindowStates state = m_window->windowState();
    if (state & Qt::WindowMinimized)
        return false; // 最小化期间计划原地等
    if (plan.to == WindowPlacement::Maximized) {
        // 直发全屏期 Qt 恒记最大化：撤全屏回最大化的落定即“已是最大化”
        return state.testFlag(Qt::WindowMaximized);
    }
    return !(state & (Qt::WindowMaximized | Qt::WindowFullScreen));
}

// 两拍结构：请求拍只发状态请求，落定拍才写几何（同帧写会被 WM 的中间帧钉歪）
PlanStep X11FrameBackend::advancePlacement(PlacementPlan &plan) {
    return plan.stage == kRequest ? requestPlacement(plan) : settlePlacement(plan);
}

PlanStep X11FrameBackend::requestPlacement(PlacementPlan &plan) {
    if (plan.to == WindowPlacement::Fullscreen) {
        // 最大化来源改走 EWMH 直发，免掉 Qt 分条发状态差的中间帧（全程不碰 flags、
        // Qt 侧恒记最大化）；其余来源走 Qt 状态机。小窗来源先撇壳
        if (plan.from == WindowPlacement::Mini)
            ensureMiniShell(false);
        if (plan.from == WindowPlacement::Maximized)
            m_fsStateDirect = true;
        ensureFullscreen(true);
        return PlanStep::Done;
    }
    if (plan.to == WindowPlacement::Mini) {
        // 普通来源无状态可撤，一拍到位
        if (plan.from == WindowPlacement::Normal) {
            ensureMiniShell(true);
            ensureMiniRect();
            return PlanStep::Done;
        }
        // 全屏来源先撤全屏（直发期一并退役缓存）；直发期 Qt 恒记最大化而目标是小窗，
        // 不真撤掉最大化就等不到落定、小窗矩形也会被 WM 的还原盖回最大化尺寸
        const bool needUnmax = plan.from != WindowPlacement::Fullscreen || m_fsStateDirect;
        ensureFullscreen(false);
        if (needUnmax)
            ensureMaximized(false);
        ensureMiniShell(true);
        plan.stage = kSettle;
        return PlanStep::AwaitSettle;
    }
    if (plan.from == WindowPlacement::Fullscreen) {
        const bool wasDirect = m_fsStateDirect;
        ensureFullscreen(false); // 一行几何不发：WM 记得进全屏前的几何并分两拍恢复
        if (wasDirect) {
            // 撤直发全屏本身不动 MAXIMIZED，只在目标就是最大化时成立；否则必须真撤掉
            // Qt 记的"最大化"，不然窗口停在最大化态、几何又被还原盖回最大化尺寸
            if (plan.to == WindowPlacement::Maximized)
                return PlanStep::Done;
            ensureMaximized(false);
        }
        plan.stage = kSettle;
        return PlanStep::AwaitSettle;
    }
    if (plan.from == WindowPlacement::Mini) {
        ensureMiniShell(false);
        // 位置分量有效：先几何后状态请求
        ensurePlacementRect(plan.normalRect);
        ensureMaximized(plan.to == WindowPlacement::Maximized);
        return PlanStep::Done;
    }
    // 普通域（最大化 ↔ 还原）：几何交 WM 精确恢复，能交给 WM 的不自己种
    ensureMaximized(plan.to == WindowPlacement::Maximized);
    return PlanStep::Done;
}

PlanStep X11FrameBackend::settlePlacement(PlacementPlan &plan) {
    if (plan.to == WindowPlacement::Mini) {
        ensureMiniRect();
        return PlanStep::Done;
    }
    if (plan.from == WindowPlacement::Fullscreen) {
        if (plan.to == WindowPlacement::Maximized)
            ensureMaximized(true);
        else
            // WM 还原的是"进入全屏前"的矩形，那可能已是小窗矩形（互切进来的全屏）：
            // 普通态尺寸真相取 base 快照，落定后按它写回
            ensurePlacementRect(plan.normalRect);
        return PlanStep::Done;
    }
    return PlanStep::Done;
}

// 直发期由 EWMH 承载（Qt 侧恒记最大化），撤直发全屏时一并退役缓存；非直发走 Qt 状态机
void X11FrameBackend::ensureFullscreen(bool fullscreen) {
    if (!m_fsStateDirect) {
        m_window->setWindowState(fullscreen ? Qt::WindowFullScreen : Qt::WindowNoState);
        return;
    }
    setWindowFullscreenEwmh(m_window->winId(), fullscreen);
    if (!fullscreen)
        m_fsStateDirect = false;
}

void X11FrameBackend::ensureMaximized(bool maximized) {
    m_window->setWindowState(maximized ? Qt::WindowMaximized : Qt::WindowNoState);
}

void X11FrameBackend::ensureMiniShell(bool mini) {
    // skip-taskbar 直发；进出小窗对称
    setWindowSkipTaskbarEwmh(m_window->winId(), mini);
}

void X11FrameBackend::ensurePlacementRect(const QRect &rect) {
    // 位置分量有效：整矩形下发
    m_window->setGeometry(rect);
}

void X11FrameBackend::ensureMiniRect() {
    // 贴工作区右下角；视频宽取默认值，高按视频比例
    const QSize client =
        FrameMetrics::miniClientSizeForVideoWidth(App::miniDefaultWidth(), m_host->videoRatio());
    const QRect work = m_window->screen()->availableGeometry();
    ensurePlacementRect(QRect(
        QPoint(work.right() + 1 - client.width(), work.bottom() + 1 - client.height()), client));
}
