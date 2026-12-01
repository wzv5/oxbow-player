#include "pch.h"

#include "platform/WinFrameBackend.h"

#include "Constants.h"
#include "WindowStateHost.h"
#include "platform/TaskbarIntegration.h"
#include "platform/WinFrameless.h"
#include "platform/WinFramelessMessages.h"
#include "ui/FrameMetrics.h"

WinFrameBackend::WinFrameBackend(QWidget *window, WindowTitleBar *titleBar, WindowStateHost *host)
    : m_window(window), m_host(host),
      m_messages(std::make_unique<WinFramelessMessages>(window, titleBar, host, nullptr)) {}

// 析构落此：头文件里 m_messages 的目标类型只有前向声明
WinFrameBackend::~WinFrameBackend() = default;

void WinFrameBackend::applyCreationFixups() {
    m_rounded = WinFrameless::applyCreationFixups(m_window->winId());
}

void WinFrameBackend::setRounded(bool rounded) {
    // 构造期取 winId 会提前创建原生窗
    if (!m_window->windowHandle())
        return;
    m_rounded = WinFrameless::setRounded(m_window->winId(), rounded);
}

bool WinFrameBackend::roundedCorners() const { return m_rounded; }

void WinFrameBackend::showSystemMenu(const QPoint &globalPos) {
    // 自驱动形态没有 NC 命中通道，删掉移动 / 大小项
    WinFrameless::showSystemMenu(m_window->winId(), globalPos, m_window->devicePixelRatioF(),
                                 m_host->mini(), !nativeGestures());
}

QRect WinFrameBackend::normalPlacementRect() const {
    return WinFrameless::normalPlacementRect(m_window->winId(), m_window->devicePixelRatioF());
}

// 还原几何同步落定，没有分拍抵达的中间帧
bool WinFrameBackend::geometrySettlesAsynchronously() const { return false; }

void WinFrameBackend::applyTopmost(bool topmost) {
    WinFrameless::setWindowTopmost(m_window->winId(), topmost);
}

bool WinFrameBackend::handleMessage(void *message, qintptr *result) {
    const MSG *msg = static_cast<MSG *>(message);
    // 键盘来源的 appcommand 落 DefWindowProc 会被转给 SMTC，与伴随 keydown 注入的
    // keypress 重复执行
    if (msg->message == WM_APPCOMMAND && GET_DEVICE_LPARAM(msg->lParam) == FAPPCOMMAND_KEY &&
        GET_APPCOMMAND_LPARAM(msg->lParam) != APPCOMMAND_BROWSER_HOME) {
        *result = TRUE;
        return true;
    }
    return m_messages->handleMessage(message, result);
}

void WinFrameBackend::clearDragAnchors() { m_messages->clearDragAnchors(); }

void WinFrameBackend::detach() { m_messages->detach(); }

bool WinFrameBackend::nativeGestures() const {
#if defined(OXBOW_PUREQT)
    return false;
#else
    return true;
#endif
}

void WinFrameBackend::beginSystemMove(const QPoint &) {
    if (auto *w = m_window->windowHandle())
        w->startSystemMove();
}

void WinFrameBackend::beginSystemResize(Qt::Edges edges, const QPoint &) {
    // 最大化态不接缩放
    if (m_host->placement() == WindowPlacement::Maximized)
        return;
    if (auto *w = m_window->windowHandle())
        w->startSystemResize(edges);
}

// 形态转移在 Windows 全程同步落定：一次调用内按序执行全部原语并返回 Done。顺序是
// 壳 / 状态先行、几何随后（UI 段已在主窗的请求编排里先走完）
PlanStep WinFrameBackend::advancePlacement(PlacementPlan &plan) {
    if (plan.to == WindowPlacement::Fullscreen) {
        if (plan.from == WindowPlacement::Mini)
            ensureMiniShell(plan); // 撇壳：任务栏按钮恢复（与 fs→mini 的先放后隐对称）
        enterFullscreen(plan);
    } else if (plan.to == WindowPlacement::Mini) {
        // 去框样式承载最大化动画与自动方角，不得带进小窗与后续最大化（无去框则空转）
        restoreFullscreenFrame();
        ensureMiniShell(plan);
        ensureMiniRect();
    } else if (plan.from == WindowPlacement::Fullscreen) {
        exitFullscreen(plan);
    } else if (plan.from == WindowPlacement::Mini) {
        ensureMiniShell(plan);
        // 迷你矩形直接进最大化（一拍），还原矩形随后补记（窗已最大化，仅更新记录、
        // 无视觉动作）；回普通则按快照落矩形
        if (plan.to == WindowPlacement::Maximized)
            ensureMaximized(plan);
        else
            ensurePlacementRect(plan.normalRect);
    } else {
        // 普通域：最大化 ↔ 还原
        ensureMaximized(plan);
    }
    return PlanStep::Done;
}

// 进入全屏：最大化来源去框后原生下发 monitor 矩形，窗口态保持最大化、rcNormal 不改写，
// 还原动画与任务栏覆盖由系统按最大化态记账；普通与小窗来源走 Qt 的手动几何全屏
void WinFrameBackend::enterFullscreen(const PlacementPlan &plan) {
    if (plan.from != WindowPlacement::Maximized) {
        m_window->setGeometry(m_window->screen()->geometry()); // 覆盖任务栏区
        return;
    }
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style &= ~(WS_CAPTION | WS_DLGFRAME | WS_THICKFRAME);
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    // 去框后须先原地刷 NC 让系统重算最大化矩形；与尺寸下发挤在一拍会被按旧矩形钳住高度
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    m_fullscreenFrameless = true;
    ensurePlacementRect(m_window->screen()->geometry());
}

// 退出全屏：先去框还原，再按去向落矩形——最大化去向保持窗口态、矩形落回工作区（rcNormal
// 不动）；普通去向按快照矩形恢复（手动几何全屏不经系统恢复）
void WinFrameBackend::exitFullscreen(PlacementPlan &plan) {
    restoreFullscreenFrame();
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (plan.to == WindowPlacement::Normal) {
        m_window->setGeometry(plan.normalRect);
        return;
    }
    if (IsZoomed(hwnd)) {
        ensurePlacementRect(m_window->screen()->availableGeometry());
        return;
    }
    // 小窗 / 普通来源进的全屏：全屏期窗口从未最大化，只铺工作区矩形会让原生态停在普通
    // （外观像最大化、IsZoomed=0，随后的还原一步既无事件也无动作）→ 真下发最大化并补
    // rcNormal 记账
    ensureMaximized(plan);
}

// 全屏期去框的还原（进入侧的对称收口）：样式写后原地刷 NC，样式与矩形分两拍；
// 无去框则空转
void WinFrameBackend::restoreFullscreenFrame() {
    if (!m_fullscreenFrameless)
        return;
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style |= WS_CAPTION | WS_DLGFRAME | WS_THICKFRAME;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    m_fullscreenFrameless = false;
}

// 去向即 plan.to：最大化走状态请求 + rcNormal 记账（读写同源 WinFrameless 通道），
// 还原只发状态请求
void WinFrameBackend::ensureMaximized(PlacementPlan &plan) {
    if (plan.to != WindowPlacement::Maximized) {
        m_window->setWindowState(Qt::WindowNoState);
        return;
    }
    m_window->setWindowState(Qt::WindowMaximized);
    WinFrameless::setPlacementAtomic(m_window->winId(), plan.normalRect,
                                     m_window->devicePixelRatioF());
}

// 任务栏壳的唯一出口：进壳（TOOLWINDOW）前撤最大化，撇壳（APPWINDOW）后按钮重放
void WinFrameBackend::ensureMiniShell(PlacementPlan &plan) {
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (plan.to != WindowPlacement::Mini) {
        WinFrameless::setMiniShell(m_window->winId(), false);
        // 重放：shell 重发 TaskbarButtonCreated 走既有 buttonReady 路径；未重发则
        // 下一拍主动重放（含 AddTab 兜底）
        if (auto *taskbar = m_window->findChild<TaskbarIntegration *>())
            QTimer::singleShot(0, taskbar, [taskbar] { taskbar->replayAfterMiniExit(); });
        return;
    }
    // 先撤最大化再改壳，否则还原分两段可见。判据不只看计划发起前形态——最大化来源进全屏
    // 后窗口态一直是最大化，退小窗同样要撤（执行时产品形态已是 Mini，placement() 不反映
    // “从最大化进”）；否则最大化矩形把小窗矩形钳住，产品自称小窗、窗口仍满屏
    if (plan.from == WindowPlacement::Maximized || IsZoomed(hwnd))
        WinFrameless::clearMaximized(m_window->winId());
    WinFrameless::setMiniShell(m_window->winId(), true);
    // 任务栏按钮随 TOOLWINDOW 消失，先废缓存并摘除
    if (auto *taskbar = m_window->findChild<TaskbarIntegration *>())
        taskbar->hideButton();
}

void WinFrameBackend::ensureMiniRect() {
    // 目标几何：视频宽取默认值，高按视频比例（无流按 16:9），贴工作区右下角（无框即
    // 精确贴角）
    const QSize client =
        FrameMetrics::miniClientSizeForVideoWidth(App::miniDefaultWidth(), m_host->videoRatio());
    const QRect work = m_window->screen()->availableGeometry();
    ensurePlacementRect(QRect(
        QPoint(work.right() + 1 - client.width(), work.bottom() + 1 - client.height()), client));
}

// 直发 SetWindowPos 绕过 Qt 按窗口态的矩形钳制；不切窗口态、不动 rcNormal
void WinFrameBackend::ensurePlacementRect(const QRect &rect) {
    SetWindowPos(reinterpret_cast<HWND>(m_window->winId()), nullptr, rect.x(), rect.y(),
                 rect.width(), rect.height(),
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_FRAMECHANGED);
}
