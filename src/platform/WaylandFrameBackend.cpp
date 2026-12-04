#include "pch.h"

#include "platform/WaylandFrameBackend.h"

#include "Constants.h"
#include "WindowStateHost.h"
#include "ui/FrameMetrics.h"

namespace {

// 计划推进的私有阶段号（主窗只透传）：请求已发出、回灌落定后收口、补发最大化后等状态
enum WaylandStage { kRequest = 0, kSettle = 1, kMaxRequest = 2 };

} // namespace

WaylandFrameBackend::WaylandFrameBackend(QWidget *window, WindowStateHost *host)
    : m_window(window), m_host(host) {}

// configure 异步抵达，形态转移的几何分拍落定
bool WaylandFrameBackend::geometrySettlesAsynchronously() const { return true; }

// 顶层位置由合成器独占：程序性 move 只改 Qt 记账，位置读数活在假空间
bool WaylandFrameBackend::positionAuthoritative() const { return false; }

// xdg_toplevel 无置顶协议
bool WaylandFrameBackend::supportsTopmost() const { return false; }

// 含小窗在内的全部形态都用系统手势（自驱动环路在原生 Wayland 永不进入）
bool WaylandFrameBackend::nativeGestures() const { return true; }

// 坐标实参无用：请求按 grab serial 发，合成器自知指针位
void WaylandFrameBackend::beginSystemMove(const QPoint &) {
    if (QWindow *handle = m_window->windowHandle())
        handle->startSystemMove();
}

bool WaylandFrameBackend::beginSystemResize(Qt::Edges edges, const QPoint &) {
    // 最大化态不接缩放（Qt 记账会被几何写清位，不作依据）
    if (m_host->placement() == WindowPlacement::Maximized)
        return true;
    if (QWindow *handle = m_window->windowHandle())
        handle->startSystemResize(edges);
    return true;
}

// 落定判据按阶段分档：等几何的阶段必须由自发 configure 回灌驱动（同帧写几何会被中间帧
// 钉歪）；只等窗口态的阶段连状态回灌也能收口
bool WaylandFrameBackend::placementReadyToAdvance(const PlacementPlan &plan,
                                                  bool spontaneous) const {
    const Qt::WindowStates state = m_window->windowState();
    if (state & Qt::WindowMinimized)
        return false; // 最小化期间计划原地等
    switch (plan.stage) {
    case kRequest:
        return false; // 请求拍不经判据
    case kMaxRequest:
        // 补发最大化之后只等状态落地，尺寸那一拍不是必要条件
        return state.testFlag(Qt::WindowMaximized);
    case kSettle:
        if (!spontaneous)
            return false;
        // 落定为"目标态已到达"。退全屏回最大化时例外：KWin 撤全屏只回覆盖前尺寸的普通态、
        // 不恢复最大化，故本拍只等"全屏已撤"，补发后再进 kMaxRequest
        if (plan.to == WindowPlacement::Maximized)
            return !(state & Qt::WindowFullScreen);
        return !(state & (Qt::WindowMaximized | Qt::WindowFullScreen));
    }
    return false;
}

PlanStep WaylandFrameBackend::advancePlacement(PlacementPlan &plan) {
    return plan.stage == kRequest ? requestPlacement(plan) : settlePlacement(plan);
}

// 请求拍：只发状态请求与"一拍能到位"的几何，需要等回灌的转 kSettle
PlanStep WaylandFrameBackend::requestPlacement(PlacementPlan &plan) {
    // 跨越小窗边界即作废保比观察：进入时从零起步，离开（含与全屏互切）时不留旧基准
    if (plan.to == WindowPlacement::Mini || plan.from == WindowPlacement::Mini)
        m_miniAspect.reset();

    if (plan.to == WindowPlacement::Fullscreen) {
        // 进 / 切到全屏：一轮状态请求即正确（最大化来源是"清最大化 + 请求全屏"原子对），
        // 几何落定交既有落位链
        ensureFullscreen(true);
        return PlanStep::Done;
    }
    if (plan.to == WindowPlacement::Mini) {
        // 普通来源没有状态要撤，一拍定尺；最大化 / 全屏来源先撤状态等回灌——同拍的几何
        // 会被 0 尺寸 configure 按 m_normalSize 踩回
        if (plan.from == WindowPlacement::Normal) {
            ensureMiniRect();
            return PlanStep::Done;
        }
        ensureMaximized(false); // NoState 一并撤掉全屏（差集只发 unset_fullscreen）
        plan.stage = kSettle;
        return PlanStep::AwaitSettle;
    }
    if (plan.from == WindowPlacement::Mini) {
        if (plan.to == WindowPlacement::Maximized) {
            // 不预写普通尺寸：那一拍的尺寸增长是小窗位置漂移的来源候选；普通尺寸真相由
            // 快照承载，修复后移到此后 unmax 计划落定
            ensureMaximized(true);
            return PlanStep::Done;
        }
        // 回普通：按快照写尺寸（小窗不是可交合成器恢复的替代形态）
        ensurePlacementRect(plan.normalRect);
        return PlanStep::Done;
    }
    if (plan.from == WindowPlacement::Fullscreen) {
        ensureFullscreen(false); // 只撤全屏，一行几何不发（合成器记得覆盖前尺寸）
        plan.stage = kSettle;
        return PlanStep::AwaitSettle; // 等还原落定再收口，防未落定重进误采 base
    }
    if (plan.from == WindowPlacement::Maximized) {
        // 撤最大化（普通域几何命令）：落定后按 normalRect 修复，一次即归正还原记忆
        ensureMaximized(false);
        plan.stage = kSettle;
        return PlanStep::AwaitSettle;
    }
    ensureMaximized(plan.to == WindowPlacement::Maximized); // 普通 → 最大化：状态请求一拍
    return PlanStep::Done;
}

// 落定拍：目标态已到达之后才写几何
PlanStep WaylandFrameBackend::settlePlacement(PlacementPlan &plan) {
    if (plan.to == WindowPlacement::Mini) {
        ensureMiniRect();
        return PlanStep::Done;
    }
    if (plan.from == WindowPlacement::Maximized && plan.to == WindowPlacement::Normal) {
        ensurePlacementRect(plan.normalRect);
        return PlanStep::Done;
    }
    if (plan.from != WindowPlacement::Fullscreen)
        return PlanStep::Done;
    if (plan.stage == kSettle && plan.to == WindowPlacement::Maximized) {
        // 第二拍补最大化：KWin 撤全屏回的是普通态，只等 WindowMaximized 会永久悬挂；
        // 已被合成器恢复成最大化的当场收口，不必再等
        const bool alreadyMaximized = m_window->windowState().testFlag(Qt::WindowMaximized);
        ensureMaximized(true);
        if (alreadyMaximized)
            return PlanStep::Done;
        plan.stage = kMaxRequest;
        return PlanStep::AwaitSettle;
    }
    if (plan.to == WindowPlacement::Normal) {
        // 互切进来的全屏，合成器记得的是小窗尺寸而非 base 尺寸——撤全屏后按 base 快照
        // 补写，否则退普通态停在小窗大小
        ensurePlacementRect(plan.normalRect);
    }
    return PlanStep::Done;
}

QSize WaylandFrameBackend::miniAspectSize(const QSize &proposal, double ratio) {
    // 只改尺寸：摆位归合成器（提案未经修正即驱动轴基准）
    m_miniAspect.noteSystemProposal(proposal);
    return m_miniAspect.targetFor(proposal, ratio, App::miniMinWidth());
}

void WaylandFrameBackend::expectMiniResize(const QSize &target) {
    m_miniAspect.expectWrite(target);
}

void WaylandFrameBackend::noteMiniResize(const QSize &actual) { m_miniAspect.noteWrite(actual); }

void WaylandFrameBackend::ensureFullscreen(bool fullscreen) {
    if (fullscreen)
        m_window->showFullScreen(); // 最大化来源发原子对，一轮即正确
    else
        m_window->setWindowState(Qt::WindowNoState); // 差集只发 unset_fullscreen
}

void WaylandFrameBackend::ensureMaximized(bool maximized) {
    m_window->setWindowState(maximized ? Qt::WindowMaximized : Qt::WindowNoState);
}

// 位置分量无效（合成器独占）：只写尺寸，位置交合成器摆
void WaylandFrameBackend::ensurePlacementRect(const QRect &rect) { m_window->resize(rect.size()); }

void WaylandFrameBackend::ensureMiniRect() {
    // 目标几何：视频宽取默认值，高按视频比例（无流按 16:9）；位置在假空间无意义，不写
    ensurePlacementRect(QRect(QPoint(), FrameMetrics::miniClientSizeForVideoWidth(
                                            App::miniDefaultWidth(), m_host->videoRatio())));
}
