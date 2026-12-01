#include "pch.h"

#include "platform/WinFrameBackend.h"

#include "Constants.h"
#include "WindowStateHost.h"
#include "platform/TaskbarIntegration.h"
#include "ui/FrameMetrics.h"
#include "ui/WindowTitleBar.h"

namespace {

// 这三个 DWM 常量 Win11 SDK 才引入，自持一份，免得构建机 SDK 版本变成编译差异
constexpr DWORD kDwmwaCornerPreference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kDwmcpDoNotRound = 1;        // DWMWCP_DONOTROUND
constexpr DWORD kDwmcpRound = 2;             // DWMWCP_ROUND

// OXBOW_PUREQT 是唯一的自驱动回退
#if defined(OXBOW_PUREQT)
constexpr bool kNativeGestures = false;
#else
constexpr bool kNativeGestures = true;
#endif

// 主窗句柄，只接顶层窗
HWND hwndOf(QWidget *window) { return reinterpret_cast<HWND>(window->winId()); }

// DWM 圆角原地切换，返回是否生效。全屏方角抑制四角透明缺口——不走 flags 重建
bool dwmRounded(HWND hwnd, bool rounded) {
    const DWORD pref = rounded ? kDwmcpRound : kDwmcpDoNotRound;
    const HRESULT hr = DwmSetWindowAttribute(hwnd, kDwmwaCornerPreference, &pref, sizeof(pref));
    return hr == S_OK;
}

// 迷你壳：TOOLWINDOW 与 APPWINDOW 互斥，原地切换不 hide/show；NOZORDER 压住
// nullptr（=HWND_TOP）的抬升语义，Z 序不在此管
void setToolWindowShell(HWND hwnd, bool mini) {
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR updated = mini ? ((exStyle & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW)
                                  : ((exStyle & ~WS_EX_TOOLWINDOW) | WS_EX_APPWINDOW);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, updated);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// 读 rcNormalPosition，workspace 物理 ÷ dpr。不能用 normalGeometry()：最大化态它按
// frame 折算，本仓无 frame 可减，写回即每边少 8px
QRect readNormalPlacement(HWND hwnd, qreal dpr) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp))
        return QRect();
    const RECT &r = wp.rcNormalPosition;
    return QRect(QPoint(qRound(r.left / dpr), qRound(r.top / dpr)),
                 QSize(qRound((r.right - r.left) / dpr), qRound((r.bottom - r.top) / dpr)));
}

// 落还原矩形，showCmd 原样写回最大化（窗已最大化，无状态转移）。对可见窗做普通 ↔
// 最大化转移不免中间帧，故只用于补记；入参与 readNormalPlacement 同域
bool writeNormalPlacement(HWND hwnd, const QRect &normalRectWorkspaceLogical, qreal dpr) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp))
        return false;
    wp.rcNormalPosition.left = qRound(normalRectWorkspaceLogical.x() * dpr);
    wp.rcNormalPosition.top = qRound(normalRectWorkspaceLogical.y() * dpr);
    wp.rcNormalPosition.right =
        qRound((normalRectWorkspaceLogical.x() + normalRectWorkspaceLogical.width()) * dpr);
    wp.rcNormalPosition.bottom =
        qRound((normalRectWorkspaceLogical.y() + normalRectWorkspaceLogical.height()) * dpr);
    wp.showCmd = SW_SHOWMAXIMIZED;
    return SetWindowPlacement(hwnd, &wp) != FALSE;
}

// 原地解除最大化：窗口停在最大化矩形上变普通窗，不回普通矩形、无还原动画
void clearMaximizeStyle(HWND hwnd) {
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (!(style & WS_MAXIMIZE))
        return;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~WS_MAXIMIZE);
    // FRAMECHANGED 让系统按新 style 重估非客户区
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// 边组合 → Win32 边框命中码（缩放热区与光标共用）
LRESULT hitTestForEdges(Qt::Edges edges) {
    const bool left = edges & Qt::LeftEdge;
    const bool right = edges & Qt::RightEdge;
    const bool top = edges & Qt::TopEdge;
    const bool bottom = edges & Qt::BottomEdge;
    if (top && left)
        return HTTOPLEFT;
    if (top && right)
        return HTTOPRIGHT;
    if (bottom && left)
        return HTBOTTOMLEFT;
    if (bottom && right)
        return HTBOTTOMRIGHT;
    if (left)
        return HTLEFT;
    if (right)
        return HTRIGHT;
    if (top)
        return HTTOP;
    return HTBOTTOM;
}

// 屏幕物理 → 主窗客户区逻辑。原点取 ClientToScreen：最大化态客户区是工作区、窗口矩形
// 仍外扩，用窗口原点会把 NC 命中区整体平移、与自绘按钮错位
QPoint windowPosFromScreen(HWND window, POINT screen, qreal dpr) {
    POINT origin{0, 0};
    ClientToScreen(window, &origin);
    return QPoint(qRound((screen.x - origin.x) / dpr), qRound((screen.y - origin.y) / dpr));
}

QPoint windowPosFromScreen(HWND window, LPARAM screenLParam, qreal dpr) {
    return windowPosFromScreen(
        window,
        POINT{static_cast<short>(LOWORD(screenLParam)), static_cast<short>(HIWORD(screenLParam))},
        dpr);
}

} // namespace

// 原生消息层：nativeEventFilter 收子 HWND 那趟，handleMessage 收主窗窗过程那趟。
// 不持 QObject——无信号槽、无父链，过滤器由 detach() 摘除
class WinFrameBackendMessages final : public QAbstractNativeEventFilter {
  public:
    WinFrameBackendMessages(QWidget *mainWindow, WindowTitleBar *titleBar, WindowStateHost *host);
    ~WinFrameBackendMessages() override;

    // 幂等。晚于此 Host vtable 已切片，析构期原生消息经虚调用崩溃
    void detach();

    // true = 已吞
    bool handleMessage(void *message, qintptr *result);

    // 作废未吸附锚点，避免下一轮拖动按旧基准判距
    void clearDragAnchors();

  private:
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;
    bool maximizeButtonHit(const QPoint &windowPos) const;

    QWidget *m_main;
    WindowTitleBar *m_titleBar;
    WindowStateHost *m_host;
    // 吸附结果不得作下一条 WM_MOVING 的判距基准，否则慢速拖动永远脱不开；
    // 整轮拖动只用"起点 + 鼠标总位移"
    QRect m_dragOriginRect;
    QPoint m_dragCursorOrigin;
};

WinFrameBackendMessages::WinFrameBackendMessages(QWidget *mainWindow, WindowTitleBar *titleBar,
                                                 WindowStateHost *host)
    : m_main(mainWindow), m_titleBar(titleBar), m_host(host) {
    qApp->installNativeEventFilter(this);
}

WinFrameBackendMessages::~WinFrameBackendMessages() { detach(); }

void WinFrameBackendMessages::detach() {
    if (QCoreApplication::instance())
        QCoreApplication::instance()->removeNativeEventFilter(this);
}

void WinFrameBackendMessages::clearDragAnchors() {
    m_dragOriginRect = QRect();
    m_dragCursorOrigin = QPoint();
}

bool WinFrameBackendMessages::maximizeButtonHit(const QPoint &windowPos) const {
    // 全屏期标题栏重挂进浮窗，window() != m_main 且 mapTo 不成立；Mini 无此按钮
    if (!m_titleBar || m_host->fullscreen() || m_host->mini() || m_titleBar->window() != m_main)
        return false;
    const QRect r = m_titleBar->maximizeButtonRect();
    if (r.isEmpty())
        return false;
    return QRect(m_titleBar->mapTo(m_main, r.topLeft()), r.size()).contains(windowPos);
}

// 应用级过滤器：子 HWND 的命中测试 / 光标与最大化钮的 NC 鼠标 / leave。子窗铺满客户区，
// 边缘热区返 HTTRANSPARENT 让出，由主窗 handleMessage 回答边框码
bool WinFrameBackendMessages::nativeEventFilter(const QByteArray &eventType, void *message,
                                                qintptr *result) {
    Q_UNUSED(eventType);
    auto *msg = static_cast<MSG *>(message);
    // Qt 6 的过滤器分两趟：输入消息那趟 result 为空、返回 true 即吞掉；非输入消息
    // （WM_NCHITTEST / WM_SETCURSOR）只走窗过程那趟，result 有效。故 NC 按钮与 leave
    // 只在空 result 那趟处理，绝不写 *result
    const bool maxButtonMsg = msg->message == WM_NCLBUTTONDOWN || msg->message == WM_NCLBUTTONUP ||
                              msg->message == WM_NCLBUTTONDBLCLK || msg->message == WM_MOUSELEAVE ||
                              msg->message == WM_NCMOUSELEAVE;
    if (msg->message != WM_NCHITTEST && msg->message != WM_SETCURSOR && !maxButtonMsg)
        return false;
    if (!m_main->windowHandle())
        return false;
    const HWND main = hwndOf(m_main);
    if (GetAncestor(msg->hwnd, GA_ROOT) != main)
        return false;
    const qreal dpr = m_main->devicePixelRatioF();
    if (msg->message == WM_NCHITTEST) {
        if (!result)
            return false; // 非输入消息只在窗过程那趟到达，result 不应为空
        // 热区优先于最大化钮；子窗一律让出（HTTRANSPARENT）——直接在子窗上回边框码，
        // 系统会去动那个子窗。铺满屏面的形态无热区（小窗的原生缩放保比从这里命中）
        const bool edgesActive = !fillsScreen(m_host->placement()) && kNativeGestures;
        const QPoint local = windowPosFromScreen(main, msg->lParam, dpr);
        const Qt::Edges edges =
            edgesActive ? FrameMetrics::hotZoneEdges(m_main->size(), local) : Qt::Edges();
        const bool overMax = !edges && maximizeButtonHit(local);
        if (m_titleBar) {
            m_titleBar->setMaximizeButtonHovered(overMax);
            if (!overMax)
                m_titleBar->setMaximizeButtonDown(false);
            // 进系统接管的 NC 区后 Qt 不发 Leave，邻钮悬停冻结；整条重画让 widgetAt
            // 现判清掉残留
            if (overMax || edges)
                m_titleBar->update();
        }
        if (overMax) {
            if (msg->hwnd != main) {
                *result = HTTRANSPARENT;
                return true;
            }
            // 光标离开窗口（进浮窗 / 其它应用）后没有后续命中测试，靠 leave 清悬停
            TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, main, 0};
            TrackMouseEvent(&tme);
            *result = HTMAXBUTTON;
            return true;
        }
        if (msg->hwnd == main)
            return false; // 主窗边缘由 handleMessage 回答，其余交 Qt
        if (!edges)
            return false;
        *result = HTTRANSPARENT;
        return true;
    }
    if (msg->message != WM_SETCURSOR && msg->hwnd != main)
        return false;
    if (msg->message == WM_NCLBUTTONDOWN) {
        if (msg->wParam != HTMAXBUTTON)
            return false;
        if (m_titleBar && maximizeButtonHit(windowPosFromScreen(main, msg->lParam, dpr)))
            m_titleBar->setMaximizeButtonDown(true);
        // 一律吞掉：落 DefWindowProc 会画出系统自己的最大化钮；此趟 result 可能为空
        if (result)
            *result = 0;
        return true;
    }
    if (msg->message == WM_NCLBUTTONUP) {
        if (msg->wParam != HTMAXBUTTON)
            return false;
        const bool pressed = m_titleBar && m_titleBar->maximizeButtonDown();
        if (m_titleBar)
            m_titleBar->setMaximizeButtonDown(false);
        if (pressed && maximizeButtonHit(windowPosFromScreen(main, msg->lParam, dpr)))
            m_host->toggleMaximizeRestore();
        if (result)
            *result = 0;
        return true;
    }
    if (msg->message == WM_NCLBUTTONDBLCLK) {
        if (msg->wParam != HTMAXBUTTON)
            return false;
        if (result)
            *result = 0; // 首击已收口，双击不再落系统默认（避免二连切换）
        return true;
    }
    if (msg->message == WM_MOUSELEAVE || msg->message == WM_NCMOUSELEAVE) {
        POINT cur{};
        GetCursorPos(&cur);
        const bool over = maximizeButtonHit(windowPosFromScreen(main, cur, dpr));
        if (m_titleBar) {
            m_titleBar->setMaximizeButtonHovered(over);
            if (!over)
                m_titleBar->setMaximizeButtonDown(false);
            // 从 NC 区移出时 Qt 未必投递 Leave，整条重画让 widgetAt 现判清残留
            m_titleBar->update();
        }
        return false; // leave 交 Qt
    }
    // 同上热区口径：铺满屏面的形态不答 resize 光标
    if (fillsScreen(m_host->placement()) || !kNativeGestures)
        return false;
    if (!result)
        return false; // WM_SETCURSOR 同属非输入消息
    // WM_SETCURSOR：lParam 低字是命中码，边框码才答 resize 光标；客户区放行给 Qt
    LPCTSTR id = nullptr;
    switch (LOWORD(msg->lParam)) {
    case HTLEFT:
    case HTRIGHT:
        id = IDC_SIZEWE;
        break;
    case HTTOP:
    case HTBOTTOM:
        id = IDC_SIZENS;
        break;
    case HTTOPLEFT:
    case HTBOTTOMRIGHT:
        id = IDC_SIZENWSE;
        break;
    case HTTOPRIGHT:
    case HTBOTTOMLEFT:
        id = IDC_SIZENESW;
        break;
    default:
        break;
    }
    if (!id)
        return false;
    SetCursor(LoadCursor(nullptr, id));
    *result = TRUE;
    return true;
}

// 窗过程那趟的消息回答：物理↔逻辑换算在此完成（消息 RECT 均物理像素）。
// 循环外的几何回写会被原生模态循环覆写，故不走原生通道的形态由主窗自驱动环路承担
bool WinFrameBackendMessages::handleMessage(void *message, qintptr *result) {
    auto *msg = static_cast<MSG *>(message);
    // 非客户区恒为 0：style 族只为让 DWM 按标准窗口处理（最大化动画、阴影、自动方角）。
    // 最大化态直接取工作区——按 frame 内缩会露出可见 NC，招来系统按钮压住自绘按钮。
    // 全屏期仍是最大化态，改取 monitor，否则底部留黑带
    if (msg->message == WM_NCCALCSIZE) {
        if (msg->wParam) {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
            RECT &rc = params->rgrc[0];
            if (IsZoomed(msg->hwnd)) { // IsZoomed 即查 WS_MAXIMIZE
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST), &mi))
                    rc = m_host->fullscreen() ? mi.rcMonitor : mi.rcWork;
            }
        }
        *result = 0;
        return true;
    }
    // 按钮矩形只能由我们上报：DefWindowProc 按标准 caption 度量填，与自绘按钮不重合，
    // Snap Layouts 只有一小块能出浮窗。按真实自绘按钮回答（屏幕物理坐标）
    if (msg->message == WM_GETTITLEBARINFOEX) {
        auto *info = reinterpret_cast<TITLEBARINFOEX *>(msg->lParam);
        if (!info || info->cbSize < sizeof(TITLEBARINFOEX))
            return false;
        for (int i = 0; i <= CCHILDREN_TITLEBAR; ++i) {
            info->rgstate[i] = STATE_SYSTEM_INVISIBLE;
            SetRectEmpty(&info->rgrect[i]);
        }
        SetRectEmpty(&info->rcTitleBar);
        if (m_titleBar && !m_host->fullscreen() && m_titleBar->window() == m_main) {
            const qreal dpr = m_main->devicePixelRatioF();
            const auto toPhysical = [dpr](const QRect &logicalRect) {
                return RECT{qRound(logicalRect.left() * dpr), qRound(logicalRect.top() * dpr),
                            qRound((logicalRect.left() + logicalRect.width()) * dpr),
                            qRound((logicalRect.top() + logicalRect.height()) * dpr)};
            };
            const QRect tbRect(m_titleBar->mapToGlobal(QPoint(0, 0)), m_titleBar->size());
            info->rcTitleBar = toPhysical(tbRect);
            info->rgstate[0] = 0;
            info->rgrect[0] = info->rcTitleBar;
            const auto setButton = [&](int index, const QRect &localRect) {
                if (localRect.isEmpty())
                    return;
                const QRect screenRect(m_titleBar->mapToGlobal(localRect.topLeft()),
                                       localRect.size());
                info->rgstate[index] = 0;
                info->rgrect[index] = toPhysical(screenRect);
            };
            // 文档索引：0 标题栏、1 保留、2 最小化、3 最大化、4 帮助、5 关闭
            setButton(2, m_titleBar->minimizeButtonRect());
            setButton(3, m_titleBar->maximizeButtonRect());
            setButton(5, m_titleBar->closeButtonRect());
        }
        *result = 0;
        return true;
    }
    // 主窗侧命中测试：子窗让出后由这里回边框码，系统才会 resize 主窗
    if (msg->message == WM_NCHITTEST && kNativeGestures && !fillsScreen(m_host->placement())) {
        const QPoint local =
            windowPosFromScreen(msg->hwnd, msg->lParam, m_main->devicePixelRatioF());
        const Qt::Edges edges = FrameMetrics::hotZoneEdges(m_main->size(), local);
        if (edges) {
            *result = hitTestForEdges(edges);
            return true;
        }
    }
    // 拖缩下限与最大化摆位（与手势后端无关，OXBOW_PUREQT 同需）；ptMaxPosition /
    // ptMaxSize 按 rcWork 减 rcMonitor 原点口径
    if (msg->message == WM_GETMINMAXINFO) {
        auto *mmi = reinterpret_cast<MINMAXINFO *>(msg->lParam);
        const qreal dpr = m_main->devicePixelRatioF();
        const QSize hint = m_main->minimumSizeHint();
        mmi->ptMinTrackSize.x = qMax(mmi->ptMinTrackSize.x, qRound(hint.width() * dpr));
        mmi->ptMinTrackSize.y = qMax(mmi->ptMinTrackSize.y, qRound(hint.height() * dpr));
        const HWND hwnd = hwndOf(m_main);
        if (const HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)) {
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                // 全屏期报 monitor 覆盖任务栏，其余形态报工作区
                const RECT &target = m_host->fullscreen() ? mi.rcMonitor : mi.rcWork;
                mmi->ptMaxPosition.x = target.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = target.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = target.right - target.left;
                mmi->ptMaxSize.y = target.bottom - target.top;
            }
        }
        *result = 0;
        return true;
    }
#if !defined(OXBOW_PUREQT)
    // 起点锚只在进入模态循环时记一次，整轮拖动以此为基准
    if (m_host->mini() && msg->message == WM_ENTERSIZEMOVE) {
        RECT now{};
        GetWindowRect(hwndOf(m_main), &now);
        m_dragOriginRect = QRect(now.left, now.top, now.right - now.left, now.bottom - now.top);
        POINT cur{};
        GetCursorPos(&cur);
        m_dragCursorOrigin = QPoint(cur.x, cur.y);
    }
    if (m_host->mini() && msg->message == WM_EXITSIZEMOVE) {
        m_dragOriginRect = QRect(); // 作废：杜绝跨循环误用旧锚点
    }
    if (m_host->mini() && msg->message == WM_SIZING) {
        // wParam 是拖动边（WMSZ_*），判定数学在 FrameMetrics::miniResizedRect
        auto *rc = reinterpret_cast<RECT *>(msg->lParam);
        const UINT edge = static_cast<UINT>(msg->wParam);
        const qreal dpr = m_main->devicePixelRatioF();
        const QRect raw(
            QPoint(qRound(rc->left / dpr), qRound(rc->top / dpr)),
            QSize(qRound((rc->right - rc->left) / dpr), qRound((rc->bottom - rc->top) / dpr)));
        Qt::Edges edges;
        if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT)
            edges |= Qt::LeftEdge;
        if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT)
            edges |= Qt::TopEdge;
        if (edge == WMSZ_RIGHT || edge == WMSZ_TOPRIGHT || edge == WMSZ_BOTTOMRIGHT)
            edges |= Qt::RightEdge;
        if (edge == WMSZ_BOTTOM || edge == WMSZ_BOTTOMLEFT || edge == WMSZ_BOTTOMRIGHT)
            edges |= Qt::BottomEdge;
        const QRect fixed =
            FrameMetrics::miniResizedRect(raw, edges, m_host->videoRatio(), App::miniMinWidth(),
                                          m_main->screen()->availableGeometry());
        rc->left = qRound(fixed.x() * dpr);
        rc->top = qRound(fixed.y() * dpr);
        rc->right = qRound((fixed.x() + fixed.width()) * dpr);
        rc->bottom = qRound((fixed.y() + fixed.height()) * dpr);
        *result = TRUE;
        return true;
    }
    if (m_host->mini() && msg->message == WM_MOVING) {
        // 判距用"起点矩形 + 鼠标总位移"：拿系统给的 rc 判距会自反馈，慢速拖动永远脱不开
        auto *rc = reinterpret_cast<RECT *>(msg->lParam);
        RECT rawP = *rc;
        if (!m_dragOriginRect.isEmpty()) {
            POINT cur{};
            GetCursorPos(&cur);
            rawP.left = m_dragOriginRect.left() + (cur.x - m_dragCursorOrigin.x());
            rawP.top = m_dragOriginRect.top() + (cur.y - m_dragCursorOrigin.y());
            rawP.right = rawP.left + m_dragOriginRect.width();
            rawP.bottom = rawP.top + m_dragOriginRect.height();
        }
        const qreal dpr = m_main->devicePixelRatioF();
        const QRect raw(
            QPoint(qRound(rawP.left / dpr), qRound(rawP.top / dpr)),
            QSize(qRound((rawP.right - rawP.left) / dpr), qRound((rawP.bottom - rawP.top) / dpr)));
        const QPoint tl = FrameMetrics::miniSnappedTopLeft(
            raw, m_main->screen()->availableGeometry(), App::miniSnapDistancePx());
        const LONG shiftX = qRound(tl.x() * dpr) - rawP.left;
        const LONG shiftY = qRound(tl.y() * dpr) - rawP.top;
        rc->left = rawP.left + shiftX;
        rc->top = rawP.top + shiftY;
        rc->right = rawP.right + shiftX;
        rc->bottom = rawP.bottom + shiftY;
        // 改 RECT 即生效，不接管返回值
    }
#endif
    return false;
}

WinFrameBackend::WinFrameBackend(QWidget *window, WindowTitleBar *titleBar, WindowStateHost *host)
    : m_window(window), m_host(host),
      m_messages(std::make_unique<WinFrameBackendMessages>(window, titleBar, host)) {}

// 消息层类型只有前向声明，析构必须落此
WinFrameBackend::~WinFrameBackend() = default;

// 创建期补丁：补 WS_CAPTION 族与 WS_THICKFRAME 让 DWM 按标准窗口处理（最大化动画、
// 阴影、自动方角），非客户区由 WM_NCCALCSIZE 抹掉；补 WS_SYSMENU 族与 WS_EX_APPWINDOW
// 供系统菜单与任务栏；随后落常态圆角，原地改 style 不 withdraw
void WinFrameBackend::applyCreationFixups() {
    const HWND hwnd = hwndOf(m_window);
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    SetWindowLongPtrW(hwnd, GWL_STYLE,
                      style | WS_BORDER | WS_DLGFRAME | WS_THICKFRAME | WS_SYSMENU |
                          WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_APPWINDOW);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    m_rounded = dwmRounded(hwnd, true);
}

// 圆角记账的唯一写入口；构造期取 winId 会提前建原生窗，此时跳过
void WinFrameBackend::setRounded(bool rounded) {
    if (!m_window->windowHandle())
        return;
    m_rounded = dwmRounded(hwndOf(m_window), rounded);
}

bool WinFrameBackend::roundedCorners() const { return m_rounded; }

// 每次先重置回默认菜单——句柄随窗口终身，灰置 / 删除是累积修改。mini 态灰掉最小化 /
// 最大化，自驱动形态删掉移动 / 大小项（没有对应修正通道）
void WinFrameBackend::showSystemMenu(const QPoint &globalPos) {
    const HWND hwnd = hwndOf(m_window);
    GetSystemMenu(hwnd, TRUE);
    HMENU menu = GetSystemMenu(hwnd, FALSE);
    if (!menu)
        return;
    if (!nativeGestures()) {
        DeleteMenu(menu, SC_SIZE, MF_BYCOMMAND);
        DeleteMenu(menu, SC_MOVE, MF_BYCOMMAND);
    }
    if (m_host->mini()) {
        EnableMenuItem(menu, SC_MINIMIZE, MF_BYCOMMAND | MF_GRAYED);
        EnableMenuItem(menu, SC_MAXIMIZE, MF_BYCOMMAND | MF_GRAYED);
    }
    const qreal dpr = m_window->devicePixelRatioF();
    const POINT pt{qRound(globalPos.x() * dpr), qRound(globalPos.y() * dpr)};
    const int cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x,
                                     pt.y, hwnd, nullptr);
    if (cmd > 0)
        PostMessageW(hwnd, WM_SYSCOMMAND, static_cast<WPARAM>(cmd), 0);
}

QRect WinFrameBackend::normalPlacementRect() const {
    return readNormalPlacement(hwndOf(m_window), m_window->devicePixelRatioF());
}

// 还原几何同步落定，没有分拍抵达的中间帧
bool WinFrameBackend::geometrySettlesAsynchronously() const { return false; }

// 置顶 / 撤顶纯 Z 序下发，幂等
void WinFrameBackend::applyTopmost(bool topmost) {
    SetWindowPos(hwndOf(m_window), topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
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

bool WinFrameBackend::nativeGestures() const { return kNativeGestures; }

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

// 全程同步落定：一次调用跑完全序列。顺序是壳 / 状态先行、几何随后
PlanStep WinFrameBackend::advancePlacement(PlacementPlan &plan) {
    if (plan.to == WindowPlacement::Fullscreen) {
        if (plan.from == WindowPlacement::Mini)
            ensureMiniShell(plan); // 撇壳：任务栏按钮恢复
        enterFullscreen(plan);
    } else if (plan.to == WindowPlacement::Mini) {
        // 去框样式不得带进小窗与后续最大化；无去框则空转
        restoreFullscreenFrame();
        ensureMiniShell(plan);
        ensureMiniRect();
    } else if (plan.from == WindowPlacement::Fullscreen) {
        exitFullscreen(plan);
    } else if (plan.from == WindowPlacement::Mini) {
        ensureMiniShell(plan);
        // 小窗进最大化是一拍，还原矩形由 ensureMaximized 补记
        if (plan.to == WindowPlacement::Maximized)
            ensureMaximized(plan);
        else
            ensurePlacementRect(plan.normalRect);
    } else {
        ensureMaximized(plan);
    }
    return PlanStep::Done;
}

// 进全屏：最大化来源去框后原生下发 monitor 矩形，窗口态与 rcNormal 不动，还原动画由系统
// 按最大化态记账；其余来源走 Qt 手动几何
void WinFrameBackend::enterFullscreen(const PlacementPlan &plan) {
    if (plan.from != WindowPlacement::Maximized) {
        m_window->setGeometry(m_window->screen()->geometry()); // 覆盖任务栏区
        return;
    }
    const HWND hwnd = hwndOf(m_window);
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style &= ~(WS_CAPTION | WS_DLGFRAME | WS_THICKFRAME);
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    // 去框后须先原地刷 NC 让系统重算最大化矩形；与尺寸下发挤在一拍会被按旧矩形钳住高度
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    m_fullscreenFrameless = true;
    ensurePlacementRect(m_window->screen()->geometry());
}

// 退全屏：先去框还原，再按去向落矩形；普通去向按快照矩形恢复（手动几何全屏不经系统恢复）
void WinFrameBackend::exitFullscreen(PlacementPlan &plan) {
    restoreFullscreenFrame();
    const HWND hwnd = hwndOf(m_window);
    if (plan.to == WindowPlacement::Normal) {
        m_window->setGeometry(plan.normalRect);
        return;
    }
    if (IsZoomed(hwnd)) {
        ensurePlacementRect(m_window->screen()->availableGeometry());
        return;
    }
    // 小窗 / 普通来源进的全屏：全屏期窗口从未最大化，只铺工作区会让原生态停在普通，随后
    // 的还原一步既无事件也无动作 → 真下发最大化并补 rcNormal 记账
    ensureMaximized(plan);
}

// 全屏期去框的还原：样式写完原地刷 NC，样式与矩形分两拍
void WinFrameBackend::restoreFullscreenFrame() {
    if (!m_fullscreenFrameless)
        return;
    const HWND hwnd = hwndOf(m_window);
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style |= WS_CAPTION | WS_DLGFRAME | WS_THICKFRAME;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    m_fullscreenFrameless = false;
}

// 最大化走状态请求 + rcNormal 记账，还原只发状态请求
void WinFrameBackend::ensureMaximized(PlacementPlan &plan) {
    if (plan.to != WindowPlacement::Maximized) {
        m_window->setWindowState(Qt::WindowNoState);
        return;
    }
    m_window->setWindowState(Qt::WindowMaximized);
    writeNormalPlacement(hwndOf(m_window), plan.normalRect, m_window->devicePixelRatioF());
}

// 任务栏壳的唯一出口：进壳前撤最大化，撇壳后按钮重放
void WinFrameBackend::ensureMiniShell(PlacementPlan &plan) {
    const HWND hwnd = hwndOf(m_window);
    if (plan.to != WindowPlacement::Mini) {
        setToolWindowShell(hwnd, false);
        // 重放：shell 重发 TaskbarButtonCreated 走 buttonReady 路径；未重发则下一拍主动重放
        if (auto *taskbar = m_window->findChild<TaskbarIntegration *>())
            QTimer::singleShot(0, taskbar, [taskbar] { taskbar->replayAfterMiniExit(); });
        return;
    }
    // 先撤最大化再改壳，否则还原分两段可见。还要看 IsZoomed：最大化来源进全屏后产品形态
    // 已是 Fullscreen，placement() 不反映"从最大化进"
    if (plan.from == WindowPlacement::Maximized || IsZoomed(hwnd))
        clearMaximizeStyle(hwnd);
    setToolWindowShell(hwnd, true);
    // 任务栏按钮随 TOOLWINDOW 消失，废缓存并摘除
    if (auto *taskbar = m_window->findChild<TaskbarIntegration *>())
        taskbar->hideButton();
}

void WinFrameBackend::ensureMiniRect() {
    // 视频宽取默认值、高按比例（无流按 16:9），贴工作区右下角（无框即精确贴角）
    const QSize client =
        FrameMetrics::miniClientSizeForVideoWidth(App::miniDefaultWidth(), m_host->videoRatio());
    const QRect work = m_window->screen()->availableGeometry();
    ensurePlacementRect(QRect(
        QPoint(work.right() + 1 - client.width(), work.bottom() + 1 - client.height()), client));
}

// 直发 SetWindowPos 绕过 Qt 按窗口态的矩形钳制；不切窗口态、不动 rcNormal
void WinFrameBackend::ensurePlacementRect(const QRect &rect) {
    SetWindowPos(hwndOf(m_window), nullptr, rect.x(), rect.y(), rect.width(), rect.height(),
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_FRAMECHANGED);
}
