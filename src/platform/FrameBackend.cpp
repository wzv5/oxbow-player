#include "pch.h"

#include "platform/FrameBackend.h"

#include "Constants.h"
#include "ui/FrameMetrics.h"

namespace {

using V = PlacementVerb;
using W = PlacementWaitKind;

PlacementWait none() { return {}; }

// 配置落定：等掩码内的状态位撤清
PlacementWait settled(Qt::WindowStates mask) { return {W::ConfigureSettled, mask}; }

PlacementStep step(V verb, PlacementWait wait = {}) { return {verb, wait}; }

const Qt::WindowStates kMaximized = Qt::WindowMaximized;
const Qt::WindowStates kFullscreen = Qt::WindowFullScreen;
const Qt::WindowStates kCovering = Qt::WindowMaximized | Qt::WindowFullScreen;

} // namespace

FrameBackend::FrameBackend(QWidget *window, WindowStateHost *host)
    : m_window(window), m_host(host) {}

// 步骤表。撤覆盖态后写几何的格先撤状态、等配置落定再写（同帧写会被 WM 还原帧盖回）；
// 撤全屏进最大化只等全屏位——WM 可能只回普通态，等最大化位会死锁，最大化由后一步补发。
// 撤全屏与撤最大化连发：非直发下两者都落成 NoState、第二步被 Qt 同值短路；xcb 直发期
// Qt 仍记最大化，第二步才是真撤，表里因此不出现直发分支。
std::vector<PlacementStep> FrameBackend::placementSteps(const PlacementPlan &plan,
                                                        bool trustsRestore) {
    using P = WindowPlacement;
    std::vector<PlacementStep> steps;
    if (plan.to == P::Fullscreen) {
        if (plan.from == P::Mini)
            steps.push_back(step(V::MiniShellOff));
        steps.push_back(step(V::FullscreenOn));
        return steps;
    }
    if (plan.to == P::Mini) {
        if (plan.from == P::Normal) {
            steps.push_back(step(V::MiniShellOn));
            steps.push_back(step(V::MiniRect));
            return steps;
        }
        steps.push_back(step(V::FullscreenOff));
        steps.push_back(step(V::MaximizeOff));
        steps.push_back(step(V::MiniShellOn, settled(kCovering)));
        steps.push_back(step(V::MiniRect));
        return steps;
    }
    if (plan.from == P::Fullscreen) {
        steps.push_back(
            step(V::FullscreenOff, plan.to == P::Maximized ? settled(kFullscreen) : none()));
        if (plan.to == P::Maximized) {
            steps.push_back(step(V::MaximizeOn));
            return steps;
        }
        steps.push_back(step(V::MaximizeOff, settled(kCovering)));
        steps.push_back(step(V::NormalRect));
        return steps;
    }
    if (plan.from == P::Mini) {
        steps.push_back(step(V::MiniShellOff));
        steps.push_back(step(plan.to == P::Maximized ? V::MaximizeOn : V::NormalRect));
        return steps;
    }
    // 普通域（最大化 ↔ 还原）
    if (plan.to == P::Maximized) {
        steps.push_back(step(V::MaximizeOn));
        return steps;
    }
    steps.push_back(step(V::MaximizeOff, trustsRestore ? none() : settled(kMaximized)));
    if (!trustsRestore)
        steps.push_back(step(V::NormalRect)); // 还原记忆不可信：落定后按快照补写
    return steps;
}

void FrameBackend::runPlacementVerb(PlacementVerb verb, PlacementPlan &plan) {
    switch (verb) {
    case V::FullscreenOn:
        applyFullscreenOn(plan);
        break;
    case V::FullscreenOff:
        applyFullscreenOff(plan);
        break;
    case V::MaximizeOn: {
        // 记在执行前：Qt 状态位随 setWindowState 同步更新，执行后读不出之前是否已置
        const bool requestIsReal = !(m_window->windowState() & Qt::WindowMaximized);
        plan.maximizeRequested = requestIsReal;
        // 信任 WM 还原记忆时，真发最大化请求前先种下普通矩形：WM 记的还原矩形就是此刻几何，
        // 此时窗口停在小窗矩形（或被最小宽度钳过），不种会一路错到底；直发期最大化位已置，
        // 请求被 Qt 同值短路，不动几何
        if (requestIsReal && trustsWmRestoreMemory())
            applyNormalRect(plan);
        applyMaximizeOn(plan);
        break;
    }
    case V::MaximizeOff:
        applyMaximizeOff(plan);
        break;
    case V::MiniShellOn:
        applyMiniShellOn(plan);
        break;
    case V::MiniShellOff:
        applyMiniShellOff(plan);
        break;
    case V::MiniRect:
        applyMiniRect(plan);
        break;
    case V::NormalRect:
        applyNormalRect(plan);
        break;
    }
}

PlanStep FrameBackend::advancePlacement(PlacementPlan &plan) {
    if (plan.steps.empty()) {
        plan.steps = placementSteps(plan, trustsWmRestoreMemory());
        beginPlacementPlan(plan);
        plan.stepIndex = -1;
    }
    for (;;) {
        ++plan.stepIndex;
        if (plan.stepIndex >= int(plan.steps.size()))
            return PlanStep::Done;
        // 按值取：动词可能同步派发事件，计划本体在期间不保证不被替换
        const PlacementStep current = plan.steps[size_t(plan.stepIndex)];
        runPlacementVerb(current.verb, plan);
        // 刚发出的动词不可能已有回灌，即便本次执行本身由自发事件泵起
        if (current.wait.kind == W::ConfigureSettled)
            return PlanStep::AwaitSettle;
    }
}

bool FrameBackend::placementReadyToAdvance(const PlacementPlan &plan, bool spontaneous) const {
    const Qt::WindowStates state = m_window->windowState();
    if (state & Qt::WindowMinimized)
        return false; // 最小化期间计划原地等
    if (plan.stepIndex < 0 || plan.stepIndex >= int(plan.steps.size()))
        return false;
    const PlacementWait &wait = plan.steps[size_t(plan.stepIndex)].wait;
    if (wait.kind != W::ConfigureSettled)
        return false;
    // 两拍平台的兑现必须由自发 configure 回灌驱动：同帧写几何会被中间帧钉歪
    return spontaneous && !(state & wait.mask);
}

// ---- 动词默认实现：纯 Qt 公开 API ----

void FrameBackend::applyFullscreenOn(const PlacementPlan &) {
    // showFullScreen 对最大化来源是一轮完成的原子请求
    m_window->showFullScreen();
}

void FrameBackend::applyFullscreenOff(const PlacementPlan &) {
    m_window->setWindowState(Qt::WindowNoState);
}

void FrameBackend::applyMaximizeOn(const PlacementPlan &) {
    m_window->setWindowState(Qt::WindowMaximized);
}

void FrameBackend::applyMaximizeOff(const PlacementPlan &) {
    m_window->setWindowState(Qt::WindowNoState);
}

void FrameBackend::applyMiniRect(const PlacementPlan &) {
    // 位置分量有效时贴工作区右下角
    const QSize client =
        FrameMetrics::miniClientSizeForVideoWidth(App::miniDefaultWidth(), m_host->videoRatio());
    QRect rect(QPoint(), client);
    if (positionAuthoritative())
        rect.moveBottomRight(m_window->screen()->availableGeometry().bottomRight());
    applyPlacementRect(rect);
}

void FrameBackend::applyNormalRect(const PlacementPlan &plan) {
    applyPlacementRect(plan.normalRect);
}

void FrameBackend::applyPlacementRect(const QRect &rect) {
    if (rect.isEmpty())
        return; // 未就绪的快照（宽或高为零）不能下发：会把窗口抹掉
    if (positionAuthoritative())
        m_window->setGeometry(rect);
    else
        m_window->resize(rect.size());
}
