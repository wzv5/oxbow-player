#pragma once

#include "pch.h"

#include "WindowStateHost.h"

// 计划动词：幂等的平台动作；默认实现为纯 Qt 公开 API，后端只覆写有平台差异的几个。
enum class PlacementVerb {
    FullscreenOn,
    FullscreenOff,
    MaximizeOn,
    MaximizeOff,
    MiniShellOn,
    MiniShellOff,
    MiniRect,
    NormalRect,
};

// 步骤执行后的等待。Qt 状态位在 setWindowState 返回前即已写入，不表示 WM / 合成器已处理；
// 几何写只能等自发 configure 回灌，mask 内的状态位已清表示撤状态请求已被 Qt 记账。
enum class PlacementWaitKind { None, ConfigureSettled };

struct PlacementWait {
    PlacementWaitKind kind = PlacementWaitKind::None;
    Qt::WindowStates mask = {};
};

struct PlacementStep {
    PlacementVerb verb = PlacementVerb::MaximizeOn;
    PlacementWait wait;
};

// 窗口放置计划：主窗发起、后端执行的事实副本。generation 由主窗递增，旧计划的结果不得
// 收口新计划；from / to / normalRect 发起后不变，steps 与 stepIndex 由共享执行器推进。
// 退出替代形态的目的地即 to（主窗按 base 真相置值），不再另存一份。
struct PlacementPlan {
    quint64 generation = 0;
    WindowPlacement from = WindowPlacement::Normal; // 发起前的产品形态
    WindowPlacement to = WindowPlacement::Normal;   // 本次请求后的产品形态（Leave 即 base）
    QRect normalRect;                               // base 的普通矩形快照
    std::vector<PlacementStep> steps;               // 本计划的步骤序列（首拍向步骤表取）
    int stepIndex = -1;                             // 格内步骤下标；-1 = 尚未执行任何步骤
    // 本计划是否真发出过最大化请求（执行 MaximizeOn 前最大化位未置）：xcb 直发全屏期 Qt
    // 恒记最大化，退出侧的 MaximizeOn 被同值短路；主窗据它决定分栏兑现是否排除此前配置
    bool maximizeRequested = false;
};

enum class PlanStep { Done, AwaitSettle };

// 窗框平台后端基类；默认实现即「本平台没有额外动作」。
// 后端只持机制、不持窗口态真相：形态转移经 PlacementPlan 推进，步骤表、执行器与落定判据
// 由基类唯一持有。
class FrameBackend {
  public:
    FrameBackend(QWidget *window, WindowStateHost *host);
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
    // true = WM 还原矩形记忆可信：进最大化前先种下普通矩形、退出不补写（xcb）；
    // false = 不预写，退出落定后按快照补写（Wayland）
    virtual bool trustsWmRestoreMemory() const { return true; }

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
    // 判断当前步骤是否已落定（由 resize / move 事件驱动）：最小化期间原地等；等待配置
    // 落定的步骤须自发事件且掩码内状态位已清
    bool placementReadyToAdvance(const PlacementPlan &plan, bool spontaneous) const;
    // 共享执行器：首拍取步骤序列，每次执行到下一个需等回灌的步骤为止，越过末步返回 Done。
    // 同步落定平台（Windows / mac）整体覆写，一次跑完全序列
    virtual PlanStep advancePlacement(PlacementPlan &plan);
    // 计划首拍前的钩子（步骤序列取定后、首步执行前）
    virtual void beginPlacementPlan(const PlacementPlan & /*plan*/) {}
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

  protected:
    // ---- 计划动词（幂等；只在共享执行器内调用）----
    virtual void applyFullscreenOn(const PlacementPlan &plan);
    virtual void applyFullscreenOff(const PlacementPlan &plan);
    virtual void applyMaximizeOn(const PlacementPlan &plan);
    virtual void applyMaximizeOff(const PlacementPlan &plan);
    // 默认无壳
    virtual void applyMiniShellOn(const PlacementPlan & /*plan*/) {}
    virtual void applyMiniShellOff(const PlacementPlan & /*plan*/) {}
    virtual void applyMiniRect(const PlacementPlan &plan);
    virtual void applyNormalRect(const PlacementPlan &plan);
    // 矩形下发：位置分量有效时整矩形下发，否则只写尺寸、位置交合成器
    virtual void applyPlacementRect(const QRect &rect);

    QWidget *m_window;
    WindowStateHost *m_host;

  private:
    // 步骤表：按 from × to 给出序列，只读能力位，不含平台名判断
    static std::vector<PlacementStep> placementSteps(const PlacementPlan &plan, bool trustsRestore);
    void runPlacementVerb(PlacementVerb verb, PlacementPlan &plan);
};
