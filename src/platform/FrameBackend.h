#pragma once

#include "pch.h"

#include "WindowStateHost.h"

// 窗口放置计划：主窗发起、后端执行的事实副本。generation 由主窗递增，旧计划的
// 结果不得收口新计划；from / to / normalRect 发起后不变，stage 由后端推进。
// 退出替代形态的目的地即 to（主窗按 base 真相置值），不再另存一份。
struct PlacementPlan {
    quint64 generation = 0;
    WindowPlacement from = WindowPlacement::Normal; // 发起前的产品形态
    WindowPlacement to = WindowPlacement::Normal;   // 本次请求后的产品形态（Leave 即 base）
    QRect normalRect;                               // base 的普通矩形快照
    int stage = 0;                                  // 后端私有推进阶段
};

enum class PlanStep { Done, AwaitSettle };

// 窗框平台后端基类；默认实现即「本平台没有额外动作」。
// 后端只持机制、不持窗口态真相：形态转移经 PlacementPlan 推进，每次
// advancePlacement 只执行一个幂等原语或推进一个阶段，返回 AwaitSettle 等平台回包，
// Done 收口。
class FrameBackend {
  public:
    virtual ~FrameBackend() = default;

    // 创建期补丁：style 族与常态圆角
    virtual void applyCreationFixups() {}
    virtual void setRounded(bool /*rounded*/) {}
    virtual bool roundedCorners() const { return false; }

    virtual void showSystemMenu(const QPoint & /*globalPos*/) {}

    // workspace 逻辑坐标；失败返回空矩形
    virtual QRect normalPlacementRect() const { return {}; }
    // true = 形态转移的几何分拍抵达（xcb configure 两拍 / Wayland configure 异步）
    virtual bool geometrySettlesAsynchronously() const { return false; }
    // true = 程序性摆位与位置读数有效；假（合成器独占顶层位置）时只信尺寸分量
    virtual bool positionAuthoritative() const { return true; }
    // true = 本平台支持置顶（原生 Wayland 无协议）
    virtual bool supportsTopmost() const { return true; }
    virtual void applyTopmost(bool /*topmost*/) {}

    // true = 已吞
    virtual bool handleMessage(void * /*message*/, qintptr * /*result*/) { return false; }
    virtual void clearDragAnchors() {}
    virtual void detach() {}

    virtual bool nativeGestures() const { return false; }
    // 当前形态的装饰由系统给时返回 true：主窗据此让出自绘标题带、边环与热区。
    // mac 只在迷你壳转自绘（N139）
    virtual bool systemOwnsChrome() const { return false; }
    virtual void beginSystemMove(const QPoint & /*globalPos*/) {}
    // 返回是否受理缩放（受理即进入系统模态循环）；true 含系统明确拒绝的场合——那些
    // 情形没有替代通道，自驱动环路只会违约束或空转。false 表示本平台无此原语
    // （N139：mac 迷你缩放，Cocoa 无 startSystemResize）
    virtual bool beginSystemResize(Qt::Edges /*edges*/, const QPoint & /*globalPos*/) {
        return false;
    }

    // ---- 计划推进 ----
    // 判断 plan 当前阶段是否已落定（由 resizeEvent / moveEvent / 状态回灌驱动），
    // spontaneous 取自当拍事件；阶段判据由后端结合 plan.stage 表达。
    virtual bool placementReadyToAdvance(const PlacementPlan & /*plan*/,
                                         bool /*spontaneous*/) const {
        return true;
    }
    // 执行一步并报告下一步（Done = 计划完成）。同步落定平台可一次跑完全序列，
    // 异步平台不得同帧写几何
    virtual PlanStep advancePlacement(PlacementPlan & /*plan*/) { return PlanStep::Done; }
    // Qt 侧窗口态同步会按窗口标志把平台壳覆盖回默认形态，壳切换须在其后再落一次；
    // 默认无壳
    virtual void refreshPlacementShell() {}

#ifdef OXBOW_WINTRACE
    // ---- 取证面（仅取证构建存在，产品路径不读）----
    // 平台过渡是否在途：过渡期窗口不发事件，取证侧不得把这段无事件当成"已落定"
    virtual bool placementInFlight() const { return false; }
    // 退场靠超时兜底的累计次数
    virtual int exitTimeoutCount() const { return 0; }
#endif

    // ---- 小窗保比三挂钩（默认空转；调用点无平台名判断）----
    // 自发 configure 提案 → 保比目标（基准记未经修正的提案）
    virtual QSize miniAspectSize(const QSize &proposal, double /*ratio*/) { return proposal; }
    // 程序性写回登记与收口（外部定尺走收口即整体作废）
    virtual void expectMiniResize(const QSize & /*target*/) {}
    virtual void noteMiniResize(const QSize & /*actual*/) {}
};
