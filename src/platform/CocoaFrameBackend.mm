// macOS 窗框后端实现（N139）：窗口构造期即 titled，这里只做 AppKit 侧机制——
// styleMask 切换、level、原生 Space 单拍落定与绿按钮全屏回灌（自身请求的通知等值吸收）。
// 全屏标题栏由 AppKit 搬进 NSToolbarFullScreenWindow 随菜单栏显隐；自驱 alpha 会留下空白条
// 且早于菜单栏触发，故不碰。Qt 几何按 content rect，本文件不换算外框。

#include "platform/CocoaFrameBackend.h"

#include "Constants.h"
#include "ui/FrameMetrics.h"

#import <AppKit/AppKit.h>

namespace {

// winId 强制原生窗口成立，首帧装配段才可调用
NSWindow *nswOf(QWidget *window) {
    if (!window || !window->windowHandle())
        return nullptr;
    // WId 是整数：ARC 下先落 void*，再经 __bridge 进对象指针
    NSView *view = (__bridge NSView *)(void *)window->winId();
    return view.window;
}

// 兜底上限：超过即按"通知丢了"处理，与轨迹记录器的首事件门同量级
constexpr int kPendingSettleTimeoutMs = 1500;

} // namespace

// 绿按钮进出全屏不经产品请求路径，经 NSWindow 通知回灌；自身请求到达时形态已翻转，
// 等值吸收
@interface OxbowFullscreenObserver : NSObject {
    CocoaFrameBackend *_backend;
    NSArray<id<NSObject>> *_tokens;
}
- (instancetype)initWithBackend:(CocoaFrameBackend *)backend;
- (void)startForWindow:(NSWindow *)window;
- (void)stop;
- (void)detachBackend;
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
        [NSNotificationCenter.defaultCenter
            addObserverForName:NSWindowDidEnterFullScreenNotification
                        object:window
                         queue:nil
                    usingBlock:^(__unused NSNotification *note) {
                      OxbowFullscreenObserver *strongSelf = weakSelf;
                      if (strongSelf->_backend)
                          strongSelf->_backend->handleNativeFullscreenEntered();
                    }],
        [NSNotificationCenter.defaultCenter
            addObserverForName:NSWindowDidExitFullScreenNotification
                        object:window
                         queue:nil
                    usingBlock:^(__unused NSNotification *note) {
                      OxbowFullscreenObserver *strongSelf = weakSelf;
                      if (strongSelf->_backend)
                          strongSelf->_backend->handleNativeFullscreenExited();
                    }],
    ];
}

- (void)stop {
    for (id<NSObject> token in _tokens)
        [NSNotificationCenter.defaultCenter removeObserver:token];
    _tokens = nil;
}

- (void)detachBackend {
    _backend = nullptr;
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
        OxbowFullscreenObserver *observer = (__bridge_transfer OxbowFullscreenObserver *)m_observer;
        m_observer = nullptr;
        // 先摘后端的裸指针：观察者此后不再回灌，也就不再触达已析构的窗口
        [observer detachBackend];
        [observer stop];
    }
    m_window = nullptr;
    m_host = nullptr;
}

// —— 原生全屏通知 → 产品形态 ——

void CocoaFrameBackend::handleNativeFullscreenEnter() {
    m_phase = SpacePhase::Entering;
    if (!m_host || m_host->fullscreen())
        return;
    m_host->requestAlternatePlacement(WindowPlacement::Fullscreen);
}

void CocoaFrameBackend::handleNativeFullscreenEntered() {
    if (m_phase != SpacePhase::Entering)
        return;
    if (!m_pending) {
        m_phase = SpacePhase::Idle;
        return;
    }
    // 过渡期里发起的退场会被进场收尾顶掉，须等这一刻；却不能在通知回调里同步起手——
    // AppKit 会丢掉请求，故让出一轮。这一轮里待办可能被替换，执行时按当前待办重判
    QTimer::singleShot(0, m_window, [this] {
        if (m_phase != SpacePhase::Entering || !m_pending)
            return;
        if (m_pending->target == WindowPlacement::Fullscreen) {
            dropPending(); // 末发即全屏：已经在了
            m_phase = SpacePhase::Idle;
            return;
        }
        beginExit();
    });
}

void CocoaFrameBackend::handleNativeFullscreenExit() {
    // WillExit 起算在途：DidExit 之前不写壳
    m_phase = SpacePhase::Exiting;
    if (!m_host)
        return;
    if (m_host->fullscreen()) {
        m_host->requestAlternatePlacement(WindowPlacement::Fullscreen); // 同值即 Leave
        return;
    }
    // 产品侧已发起退场：壳与定尺由待办承接
}

void CocoaFrameBackend::handleNativeFullscreenExited() {
    // 进场已重新起手时这条 DidExit 是上一次退场的尾巴：待办留给 DidEnter 收口
    if (m_phase == SpacePhase::Entering)
        return;
    if (m_pending) {
        // Qt 也在 DidExit 里改窗口态，同步落会与它抢，让出一轮
        QTimer::singleShot(0, m_window, [this] {
            if (m_phase == SpacePhase::Exiting)
                finishExit(false);
        });
        return;
    }
    // 无待办：绿按钮退场不必换形态，或已被新的进场顶掉——还在往里进，不能回 Idle
    if (m_host && m_host->fullscreen())
        return;
    m_phase = SpacePhase::Idle;
    // AppKit 已把掩码恢复回退出前的值，迷你壳补一刀
    if (m_host && m_host->mini())
        applyShell(false);
}

#ifdef OXBOW_WINTRACE
bool CocoaFrameBackend::placementInFlight() const { return m_phase != SpacePhase::Idle; }
#endif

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

// showFullScreen / showNormal 同步阻塞到过渡完成，落定事件在嵌套循环里被丢弃，故每个去向
// 单拍收口。过渡在途只登记待办：写壳、几何与目标原语都会被收尾吞掉
void CocoaFrameBackend::applyPlacementRequest(const PlacementPlan &plan) {
    if (m_phase != SpacePhase::Idle || plan.from == WindowPlacement::Fullscreen) {
        // 过渡在途 / 正要退场：末发为准，原语留给收尾点
        m_pending = PendingPlacement{plan.to, plan.normalRect};
        if (m_phase == SpacePhase::Idle)
            beginExit(); // 退场原语只有这一个发起口，不调就不退场
        else
            armPendingWatchdog();
        return;
    }
    applyTargetShape(plan.to);
    // 迷你 → 普通只有换壳、系统不挪窗：按快照落回原矩形
    if (plan.to == WindowPlacement::Normal && plan.from == WindowPlacement::Mini)
        m_window->setGeometry(plan.normalRect);
}

// 迷你来源先回 titled 再落形态：Space 要有标题栏可淡入
void CocoaFrameBackend::applyTargetShape(WindowPlacement target) {
    switch (target) {
    case WindowPlacement::Fullscreen:
        if (m_miniShell)
            applyShell(true);
        m_window->showFullScreen(); // 过渡由 WillEnter 通知起算
        return;
    case WindowPlacement::Mini:
        applyShell(false);
        applyMiniSize();
        return;
    case WindowPlacement::Maximized:
        if (m_miniShell)
            applyShell(true);
        m_window->showMaximized();
        return;
    case WindowPlacement::Normal:
        if (m_miniShell) {
            applyShell(true);
            return;
        }
        m_window->showNormal();
        return;
    }
}

// Qt 按窗口标志重写 styleMask，壳切换须压在它之后再落一刀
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

// 记账位按目标态更新，重复调用不产生第二次系统侧改动。过渡在途两者都停在原地：改掩码会把
// 紧接的请求落到过渡之外（N200），记账先走则会与真实掩码分家
void CocoaFrameBackend::applyShell(bool titled) {
    NSWindow *nsw = nswOf(m_window);
    if (!nsw)
        return;
    if (m_phase != SpacePhase::Idle)
        return;
    m_miniShell = !titled;
    const NSWindowStyleMask wanted =
        titled ? (NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
               : NSWindowStyleMaskBorderless;
    if (nsw.styleMask != wanted)
        nsw.styleMask = wanted;
    // 换掩码会把 first responder 收归窗口自身，keyDown 从此不进 contentView（Qt 的
    // QNSView），只剩 key equivalent 能到快捷键系统——插件键照常、mpv 键全断。
    // 只在 responder 正是窗口时交还，IME 与控件级 responder 不碰，也不改 Qt 焦点控件
    if (nsw.firstResponder == nsw && nsw.contentView)
        [nsw makeFirstResponder:nsw.contentView];
}

void CocoaFrameBackend::applyMiniSize() {
    // 迷你定尺：默认视频宽按比例、贴工作区右下角
    const QSize client =
        FrameMetrics::miniClientSizeForVideoWidth(App::miniDefaultWidth(), m_host->videoRatio());
    const QRect work = m_window->screen()->availableGeometry();
    m_window->resize(client);
    const QRect frame = m_window->frameGeometry();
    m_window->move(QPoint(work.right() + 1 - frame.width(), work.bottom() + 1 - frame.height()));
}

void CocoaFrameBackend::beginExit() {
    m_phase = SpacePhase::Exiting;
    armPendingWatchdog();   // 上限从起手时重计，不把进场那段算进来
    m_window->showNormal(); // 同步退 Space；DidExit 在过渡收尾时到
}

void CocoaFrameBackend::armPendingWatchdog() {
    const quint64 token = ++m_watchdogToken;
    QTimer::singleShot(kPendingSettleTimeoutMs, m_window, [this, token] {
        if (token == m_watchdogToken) // 待办被换或被清时 token 已变，那一挂不再算数
            finishExit(true);
    });
}

void CocoaFrameBackend::dropPending() {
    m_pending.reset();
    ++m_watchdogToken;
}

// 待办唯一兑现点：落当前那一次（中途换了也落最新）
void CocoaFrameBackend::finishExit(bool timedOut) {
    m_phase = SpacePhase::Idle;
    // 先取出再清：兑现期间的原语会进嵌套循环，可能登记新的待办
    const std::optional<PendingPlacement> pending = m_pending;
    dropPending();
    if (!pending || !m_host)
        return;
#ifdef OXBOW_WINTRACE
    if (timedOut)
        ++m_exitTimeouts;
#else
    Q_UNUSED(timedOut);
#endif
    applyTargetShape(pending->target);
    // 全屏前若是替代形态，系统还原的是那个形态的矩形，普通去向要按快照落回
    if (pending->target == WindowPlacement::Normal && pending->normalRect.isValid())
        m_window->setGeometry(pending->normalRect);
}
