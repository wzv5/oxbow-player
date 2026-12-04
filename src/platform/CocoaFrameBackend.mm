// macOS 窗框后端实现（N139）：窗口构造期即 titled，这里只做 AppKit 侧机制——
// styleMask 切换、level、原生 Space 单拍落定与绿按钮全屏回灌（自身请求的通知等值吸收）。
// 全屏标题栏由 AppKit 搬进 NSToolbarFullScreenWindow 随菜单栏显隐；自驱 alpha 会留下空白条
// 且早于菜单栏触发，故不碰。Qt 几何按 content rect，本文件不换算外框。

#include "platform/CocoaFrameBackend.h"

#include "Constants.h"
#include "ui/FrameMetrics.h"

#import <AppKit/AppKit.h>
#import <dispatch/dispatch.h>

namespace {

// winId 强制原生窗口成立，首帧装配段才可调用
NSWindow *nswOf(QWidget *window) {
    if (!window || !window->windowHandle())
        return nullptr;
    // WId 是整数：ARC 下先落 void*，再经 __bridge 进对象指针
    NSView *view = (__bridge NSView *)(void *)window->winId();
    return view.window;
}

// AppKit 在 Space 退场动画收尾才把 styleMask 恢复回退出前的值，故退场后再压几拍壳
constexpr int kShellRefreshRetries = 6;
constexpr int kShellRefreshIntervalMs = 150;

} // namespace

// 绿按钮进出全屏不经产品请求路径，经 NSWindow 通知回灌；自身请求到达时形态已翻转，
// 等值吸收。只持裸指针，detach 后置空，排队的块自弃
@interface OxbowFullscreenObserver : NSObject {
    CocoaFrameBackend *_backend;
    NSArray<id<NSObject>> *_tokens;
}
- (instancetype)initWithBackend:(CocoaFrameBackend *)backend;
- (void)startForWindow:(NSWindow *)window;
- (void)stop;
- (void)detachBackend;
// 下一轮 runloop 再落壳（全屏 → 迷你：切壳须压在系统恢复 styleMask 之后）
- (void)refreshShellNextTurn;
@end

@implementation OxbowFullscreenObserver

- (instancetype)initWithBackend:(CocoaFrameBackend *)backend {
    if ((self = [super init]))
        _backend = backend;
    return self;
}

- (void)startForWindow:(NSWindow *)window {
    __weak OxbowFullscreenObserver *weakSelf = self;
    _tokens = @[
        [NSNotificationCenter.defaultCenter
            addObserverForName:NSWindowWillEnterFullScreenNotification
                        object:window
                         queue:nil
                    usingBlock:^(__unused NSNotification *note) {
                        OxbowFullscreenObserver *strongSelf = weakSelf;
                        if (strongSelf->_backend)
                            strongSelf->_backend->handleNativeFullscreenEnter();
                    }],
        [NSNotificationCenter.defaultCenter
            addObserverForName:NSWindowWillExitFullScreenNotification
                        object:window
                         queue:nil
                    usingBlock:^(__unused NSNotification *note) {
                        OxbowFullscreenObserver *strongSelf = weakSelf;
                        if (strongSelf->_backend)
                            strongSelf->_backend->handleNativeFullscreenExit();
                    }],
    ];
}

- (void)stop {
    for (id<NSObject> token in _tokens)
        [NSNotificationCenter.defaultCenter removeObserver:token];
    _tokens = nil;
}

- (void)detachBackend { _backend = nullptr; }

- (void)refreshShellNextTurn {
    if (_backend)
        _backend->refreshPlacementShell();
}

@end

CocoaFrameBackend::CocoaFrameBackend(QWidget *window, WindowStateHost *host)
    : m_window(window), m_host(host) {}

CocoaFrameBackend::~CocoaFrameBackend() { detach(); }

void CocoaFrameBackend::applyCreationFixups() {
    NSWindow *nsw = nswOf(m_window);
    if (!nsw)
        return;
    auto *observer = [[OxbowFullscreenObserver alloc] initWithBackend:this];
    [observer startForWindow:nsw];
    m_observer = (__bridge_retained void *)observer;
}

void CocoaFrameBackend::detach() {
    if (m_observer) {
        // __bridge_transfer 收回所有权，ARC 在作用域末释放
        OxbowFullscreenObserver *observer =
            (__bridge_transfer OxbowFullscreenObserver *)m_observer;
        m_observer = nullptr;
        // 先摘后端的裸指针，再摘通知：已排队的下一轮落壳块因此自弃
        [observer detachBackend];
        [observer stop];
    }
    m_window = nullptr;
    m_host = nullptr;
}

// —— 原生全屏通知 → 产品形态 ——

void CocoaFrameBackend::handleNativeFullscreenEnter() {
    if (!m_host || m_host->fullscreen())
        return;
    m_host->requestAlternatePlacement(WindowPlacement::Fullscreen);
}

void CocoaFrameBackend::handleNativeFullscreenExit() {
    if (!m_host)
        return;
    if (m_host->fullscreen()) {
        m_host->requestAlternatePlacement(WindowPlacement::Fullscreen); // 同值即 Leave
        return;
    }
    if (!m_host->mini())
        return;
    // 全屏 → 迷你：切壳须压在 Space 退场、AppKit 恢复 styleMask 之后，故下一轮 runloop 再落；
    // 块经观察者转一手，detach 后自弃
    __weak OxbowFullscreenObserver *weakObserver =
        (__bridge OxbowFullscreenObserver *)m_observer;
    dispatch_async(dispatch_get_main_queue(), ^{
        [weakObserver refreshShellNextTurn];
    });
}

bool CocoaFrameBackend::positionAuthoritative() const {
    // 原生 zoom 不记 Windows 式还原矩形，全屏退出还原由系统做，我方不再写几何
    return false;
}

void CocoaFrameBackend::applyTopmost(bool topmost) {
    if (NSWindow *nsw = nswOf(m_window))
        nsw.level = topmost ? NSFloatingWindowLevel : NSNormalWindowLevel;
}

bool CocoaFrameBackend::nativeGestures() const { return true; }

// 迷你壳换成无框 styleMask，装饰回到自绘面（标题带是唯一退出入口、1px 收口与边缘
// 热区都成立）；其余形态标题栏、缩放边、描边全归 AppKit
bool CocoaFrameBackend::systemOwnsChrome() const { return m_host && !m_host->mini(); }

void CocoaFrameBackend::beginSystemMove(const QPoint &) {
    // 自绘标题带的拖动落到这里（迷你壳唯一现身的那条）：startSystemMove 合成按下事件
    // 交 AppKit 接管；普通 / 最大化 / 全屏的标题栏是系统的，不经此处
    if (QWindow *wh = m_window->windowHandle())
        wh->startSystemMove();
}

bool CocoaFrameBackend::beginSystemResize(Qt::Edges edges, const QPoint &) {
    // Cocoa 未实现 startSystemResize（Qt 6.12 实测恒 false），返回 false 由主窗走自驱动环路
    if (QWindow *wh = m_window->windowHandle())
        return wh->startSystemResize(edges);
    return false;
}

// —— 计划推进（单拍） ——

// showFullScreen / showNormal 同步阻塞到 Space 过渡完成，落定事件在嵌套循环里被丢弃，
// 分拍等不到第二拍——每个去向一律单拍，全屏 → 迷你按「先退 Space、再切壳」同拍做完
void CocoaFrameBackend::applyPlacementRequest(const PlacementPlan &plan) {
    if (plan.to == WindowPlacement::Fullscreen) {
        if (m_miniShell)
            applyShell(true); // 迷你 → 全屏：先回 titled，Space 才有标题栏可淡入
        m_window->showFullScreen();
        return;
    }
    if (plan.to == WindowPlacement::Mini) {
        if (plan.from == WindowPlacement::Fullscreen) {
            m_window->showNormal(); // 同步退 Space
            applyShell(false);
            // AppKit 在退场收尾把 styleMask 恢复回 titled，退场后几拍再压一遍壳才留得住
            for (int i = 1; i <= kShellRefreshRetries; ++i)
                QTimer::singleShot(i * kShellRefreshIntervalMs, m_window,
                                   [this] { refreshPlacementShell(); });
        } else {
            applyShell(false);
        }
        // 迷你定尺：默认视频宽按比例、贴工作区右下角
        const QSize client =
            FrameMetrics::miniClientSizeForVideoWidth(App::miniDefaultWidth(),
                                                      m_host->videoRatio());
        const QRect work = m_window->screen()->availableGeometry();
        m_window->resize(client);
        const QRect frame = m_window->frameGeometry();
        m_window->move(QPoint(work.right() + 1 - frame.width(),
                              work.bottom() + 1 - frame.height()));
        return;
    }
    if (plan.from == WindowPlacement::Fullscreen) {
        // 退 Space 回 base：最大化去向由状态位承接；普通去向系统自恢复原矩形
        plan.to == WindowPlacement::Maximized ? m_window->showMaximized()
                                              : m_window->showNormal();
        return;
    }
    if (plan.from == WindowPlacement::Mini) {
        applyShell(true);
        if (plan.to == WindowPlacement::Maximized)
            m_window->showMaximized();
        else
            m_window->setGeometry(plan.normalRect);
        return;
    }
    // 普通 ↔ 最大化：Qt 状态请求，系统 zoom 落几何
    if (plan.to == WindowPlacement::Maximized)
        m_window->showMaximized();
    else
        m_window->showNormal();
}

// Qt 侧窗口态同步（退出全屏）按窗口标志重写 styleMask，壳切换须在其后再落一刀
void CocoaFrameBackend::refreshPlacementShell() {
    if (!m_host)
        return;
    if (m_host->mini())
        applyShell(false);
    else if (m_miniShell)
        applyShell(true);
}

PlanStep CocoaFrameBackend::advancePlacement(PlacementPlan &plan) {
    applyPlacementRequest(plan);
    return PlanStep::Done; // 单拍收口：没有等落定的第二阶段
}

// —— 迷你壳：原地切 styleMask，不 hide/show、句柄稳定 ——

// 掩码与目标不符才写：AppKit 会在 Space 退场收尾把掩码改回 titled，补落因此是常态而非
// 异常；记账位一律按目标态更新，重复调用不产生第二次系统侧改动
void CocoaFrameBackend::applyShell(bool titled) {
    NSWindow *nsw = nswOf(m_window);
    if (!nsw)
        return;
    m_miniShell = !titled;
    const NSWindowStyleMask wanted = titled ? (NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                               NSWindowStyleMaskMiniaturizable |
                                               NSWindowStyleMaskResizable)
                                            : NSWindowStyleMaskBorderless;
    if (nsw.styleMask != wanted)
        nsw.styleMask = wanted;
}
