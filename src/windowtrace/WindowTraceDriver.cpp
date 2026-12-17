#include "pch.h"

#include "WindowTraceDriver.h"

#include "ActionManager.h"
#include "Logging.h"
#include "MainWindow.h"
#include "WindowTrace.h"
#include "platform/FrameBackend.h"
#include "platform/PlatformUtil.h"

namespace {

constexpr int kFirstEventTimeoutMs = 1500;
constexpr int kQuietMs = 400;
constexpr int kStepTimeoutMs = 4000;
constexpr qint64 kScenarioBudgetMs = 90000;

// 剧本表：wants 是空格分隔的目标态串（normal / max / fs / mini / burst），rounds 为轮数，
// external 表示后续施压由外部脚本负责。各条查什么见 `docs/wintrace-runbook.md` 的剧本表
struct ScenarioRow {
    const char *name;
    const char *wants;
    int rounds;
    bool external;
    int burst; // burst 步型的连发数（只有 rapid-toggle 用）
};

constexpr ScenarioRow kScenarios[] = {
    {"cover-seq", "max fs max normal", 1, false, 0},
    {"cover-max", "max fs max fs max normal", 1, false, 0},
    // 最大化 ↔ 小窗：量逐轮尺寸漂移
    {"max-mini", "max mini max", 20, false, 0},
    {"fs-mini", "fs mini fs normal", 10, false, 0},
    {"max-fs-mini", "max fs mini max normal", 10, false, 0},
    // 经小窗进全屏、再从全屏直接退最大化：全屏期窗口从未最大化，退出侧必须真下发最大化
    {"max-mini-fs-max", "max mini fs max normal", 10, false, 0},
    // 最大化来源直发进全屏、再直接退最大化：直发期 Qt 恒记最大化，退出侧须等撤全屏回灌后收口
    {"max-fs-max", "max fs max normal", 10, false, 0},
    {"none-mini-fs", "mini fs normal", 10, false, 0},
    // 互切组合：小窗与全屏反复互切，每次退出都回 base
    {"none-mini-fs-mini-fs-none", "mini fs mini fs normal", 10, false, 0},
    {"none-fs-mini-fs-none", "fs mini fs normal", 10, false, 0},
    // 普通态直进全屏、经小窗退普通：覆盖 Windows 退小窗回普通的补宽路径
    {"none-fs-mini-none", "fs mini normal", 10, false, 0},
    // 普通 ↔ 小窗直返环（无最大化中转）：量必写尺寸那条路径上的合成器锚定形态
    {"none-mini-none", "mini normal", 10, false, 0},
    // 快速替换：上一计划尚未落定即发反向请求，一轮 = 一次连发，末态以末发为准
    {"rapid-toggle", "burst", 1, false, 20},
    // 起点由产品自己建立（外部脚本摆不出小窗），之后的施压 / 拖拽交给外部
    {"press-mini", "mini", 1, true, 0},
    {"mini-drag", "mini", 1, true, 0},
};

} // namespace

WindowTraceDriver::WindowTraceDriver(WindowTrace *trace, MainWindow *main, ActionManager *actions,
                                     QObject *parent)
    : QObject(parent), m_trace(trace), m_main(main), m_host(main), m_actions(actions) {
    const QString spec = qEnvironmentVariable("OXBOW_WINTRACE");
    int roundsOverride = 0;
    int driftPx = 0;
    for (const QString &raw : spec.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString part = raw.trimmed();
        if (part.startsWith(QLatin1String("rounds=")))
            roundsOverride = part.mid(7).toInt();
        else if (part.startsWith(QLatin1String("inject-drift=")))
            driftPx = part.mid(13).remove(QLatin1String("px")).toInt();
    }
    loadPlan(trace->scenarioName(), roundsOverride, driftPx);
}

// 未列名的剧本一律按"纯记录 + 等外部施压"处置：外部手势的时序只能在会话外构造
void WindowTraceDriver::loadPlan(const QString &scenario, int roundsOverride, int driftPx) {
    m_driftPx = driftPx;
    m_plan.name = scenario;
    const ScenarioRow *row = nullptr;
    for (const ScenarioRow &candidate : kScenarios) {
        if (scenario == QLatin1String(candidate.name)) {
            row = &candidate;
            break;
        }
    }
    m_plan.wants = row ? QString::fromLatin1(row->wants).split(QLatin1Char(' '), Qt::SkipEmptyParts)
                       : QStringList();
    m_plan.rounds = row ? row->rounds : 1;
    m_plan.external = row == nullptr || row->external;
    m_burstShots = row ? row->burst : 0;
    if (roundsOverride > 0)
        m_plan.rounds = roundsOverride;
}

void WindowTraceDriver::start() {
    if (m_running)
        return;
    m_running = true;
    m_baseSize = m_main->size();
    OXBOW_LOG_INFO() << "wintrace driver start scenario=" << m_plan.name
                     << "rounds=" << m_plan.rounds << "steps=" << m_plan.wants.size()
                     << "external=" << m_plan.external;

    if (m_plan.external && m_plan.wants.isEmpty()) {
        m_trace->note(
            QStringLiteral("driver=external;expect=cmd-lines;scenario=%1").arg(m_plan.name));
        m_waiting = false;
        return;
    }
    beginRound();
}

QList<int> WindowTraceDriver::panesNow() const {
    return m_main && m_main->m_splitter ? m_main->m_splitter->sizes() : QList<int>();
}

void WindowTraceDriver::beginRound() {
    if (m_driftPx > 0) {
        // 负测试旋钮：只在剧本参数上扰动，不碰产品代码；每轮把基座抬 1px（可带方向）
        const QSize target = m_baseSize + QSize(m_driftPx * m_round, m_driftPx * m_round);
        m_main->resize(target);
        m_trace->note(QStringLiteral("inject-drift=%1;round=%2;base=%3x%4")
                          .arg(m_driftPx)
                          .arg(m_round)
                          .arg(target.width())
                          .arg(target.height()));
    }
    m_roundEntrySize = m_main->size();
    m_roundEntryPanes = panesNow();
    m_index = 0;
    m_trace->setPosition(m_round, m_index + 1);
    issueStep();
}

void WindowTraceDriver::issueStep() {
    m_stepStartMs = m_trace->nowMs();
    m_eventMarkSerial = m_trace->eventSerial();
    m_firstEventSeen = false;
    m_waiting = true;
    const QString want = m_plan.wants.at(m_index);
    if (want == QLatin1String("burst")) {
        // burst 步型：不插首事件门（首发自己的 resize 就是本步事件），只连续触发动作——
        // 上一计划尚未落定即发反向请求，逐发落 note。请求一律被产品接受（旧计划按代次
        // 作废），末发落到的形态写 burst-last 供判据比末态
        m_trace->beginStep(QStringLiteral("want:burst"), {}, QStringLiteral("burst"));
        for (int shot = 0; shot < m_burstShots; ++shot) {
            const bool toMini = m_host->placement() == WindowPlacement::Fullscreen;
            m_actions
                ->action(toMini ? ActionManager::Id::MiniWindow : ActionManager::Id::Fullscreen)
                ->trigger();
            m_trace->note(QStringLiteral("burst=%1;at=%2").arg(shot + 1).arg(m_trace->nowMs()));
            if (shot + 1 == m_burstShots)
                m_trace->note(QStringLiteral("burst-last=%1").arg(m_trace->coverNow()));
        }
        return;
    }
    m_trace->beginStep(QStringLiteral("want:%1").arg(want), {}, want);
    if (!issueWant(want)) {
        // 已在目标态：没有动作就没有事件，等首事件只会空耗一轮。直接按落定收口
        m_trace->note(QStringLiteral("no-op;want=%1;step=%2").arg(want).arg(m_index + 1));
        advance();
    }
}

bool WindowTraceDriver::issueWant(const QString &want) {
    // 一律走产品公开入口：全屏 / 小窗是动作实例，最大化与还原是 WindowStateHost 的统一
    // 动作。判读一律现读产品形态；want 落在异替代形态时单次 trigger 即 Switch——不能先退
    // 再进，那会把 Switch 拆成 Leave + Enter，互切机制就永远测不到
    WindowPlacement cur = m_host->placement();
    bool acted = false;
    // 退出当前替代形态（同值 trigger 即 Leave 回 base），退后再现读
    const auto leaveAlternate = [&]() {
        if (cur == WindowPlacement::Normal || cur == WindowPlacement::Maximized)
            return;
        m_actions
            ->action(cur == WindowPlacement::Fullscreen ? ActionManager::Id::Fullscreen
                                                        : ActionManager::Id::MiniWindow)
            ->trigger();
        acted = true;
        cur = m_host->placement();
    };

    if (want == QLatin1String("normal")) {
        leaveAlternate();
        if (cur == WindowPlacement::Maximized) { // base 是最大化时还须再还原一步
            m_host->toggleMaximizeRestore();
            acted = true;
        }
        return acted;
    }
    if (want == QLatin1String("max")) {
        leaveAlternate(); // base 本就是最大化时不得再切换
        if (cur != WindowPlacement::Maximized) {
            m_host->toggleMaximizeRestore();
            acted = true;
        }
        return acted;
    }
    if (want == QLatin1String("fs") || want == QLatin1String("mini")) {
        const auto id = want == QLatin1String("fs") ? ActionManager::Id::Fullscreen
                                                    : ActionManager::Id::MiniWindow;
        const WindowPlacement target =
            want == QLatin1String("fs") ? WindowPlacement::Fullscreen : WindowPlacement::Mini;
        if (cur != target) {
            m_actions->action(id)->trigger();
            acted = true;
        }
        return acted;
    }
    return false;
}

void WindowTraceDriver::tick() {
    if (!m_running || m_finished)
        return;
    const qint64 now = m_trace->nowMs();
    if (now > kScenarioBudgetMs) {
        m_trace->abort(QStringLiteral("scenario-budget-exceeded;scenario=%1;round=%2;step=%3")
                           .arg(m_plan.name)
                           .arg(m_round)
                           .arg(m_index + 1));
        m_running = false;
        return;
    }
    // 两条取证事实：兜底次数落 note，过渡在途不算静默
    FrameBackend *backend = m_main ? m_main->m_frameBackend.get() : nullptr;
    if (backend) {
        const int timeouts = backend->exitTimeoutCount();
        while (m_exitTimeoutsSeen < timeouts) {
            ++m_exitTimeoutsSeen;
            m_trace->note(QStringLiteral("fullscreen-exit-timeout=1"));
        }
    }
    if (!m_waiting)
        return;

    // 过渡在途不判静默；收尾后从那一刻重算起点
    if (backend && backend->placementInFlight()) {
        m_holdSettle = true;
    } else if (m_holdSettle) {
        m_holdSettle = false;
        m_settleFloorMs = now;
    }

    const quint64 serial = m_trace->eventSerial();
    if (!m_firstEventSeen && serial > m_eventMarkSerial)
        m_firstEventSeen = true;

    if (!m_firstEventSeen && !m_holdSettle && now - m_stepStartMs > kFirstEventTimeoutMs) {
        m_trace->noEvent(QStringLiteral("first-event-timeout;want=%1;step=%2")
                             .arg(m_plan.wants.at(m_index))
                             .arg(m_index + 1));
        advance();
        return;
    }
    if (m_firstEventSeen && !m_holdSettle) {
        const qint64 quietFor = now - qMax(m_trace->lastEventMs(), m_settleFloorMs);
        if (quietFor >= kQuietMs && m_trace->beat() > m_trace->lastEventBeat()) {
            advance();
            return;
        }
    }
    if (now - m_stepStartMs > kStepTimeoutMs) {
        m_trace->timeoutStep();
        advance();
    }
}

void WindowTraceDriver::advance() {
    const QString want = m_plan.wants.at(m_index);
    m_trace->settleStep(want);
    // burst 步不比 cover 字面：连发只有首发被接受，末态由判据脚本按 burst-first 比对
    if (want != QLatin1String("burst")) {
        const QString cover = m_trace->coverNow();
        if (cover != want)
            m_trace->anomaly(QStringLiteral("cover-mismatch;want=%1;cover=%2;step=%3")
                                 .arg(want)
                                 .arg(cover)
                                 .arg(m_index + 1));
    }

    m_waiting = false;
    ++m_index;
    if (m_index < m_plan.wants.size()) {
        m_trace->setPosition(m_round, m_index + 1);
        issueStep();
        return;
    }

    if (m_plan.external) {
        // 起点已就位，后面等外部脚本的 cmd 行；预算仍由 tick 看住
        m_trace->note(QStringLiteral("await-external=1;scenario=%1").arg(m_plan.name));
        return;
    }

    // 每轮收口：一行摘要 + 逐轮保比漂移的现场判据（同一剧本点反复跑，末态尺寸必须稳；
    // 基准取首轮末态，逐轮都比它，免得把"轮首本来就不同态"的剧本误判成漂移）
    const QSize exitSize = m_main->size();
    const QList<int> exitPanes = panesNow();
    const auto paneText = [](const QList<int> &panes) {
        return QStringLiteral("%1/%2").arg(panes.value(0)).arg(panes.value(1));
    };
    if (!m_referenceExitSize.isValid())
        m_referenceExitSize = exitSize;
    const int dx = exitSize.width() - m_referenceExitSize.width();
    const int dy = exitSize.height() - m_referenceExitSize.height();
    m_trace->summary(QStringLiteral("round=%1;entry=%2x%3;exit=%4x%5;dx=%6;dy=%7;beats=%8;"
                                    "events=%9;entry-panes=%10;panes=%11")
                         .arg(m_round)
                         .arg(m_roundEntrySize.width())
                         .arg(m_roundEntrySize.height())
                         .arg(exitSize.width())
                         .arg(exitSize.height())
                         .arg(dx)
                         .arg(dy)
                         .arg(m_trace->beat())
                         .arg(m_trace->eventSerial())
                         .arg(paneText(m_roundEntryPanes))
                         .arg(paneText(exitPanes)));
    if (dx != 0 || dy != 0)
        m_trace->anomaly(
            QStringLiteral("round-drift;round=%1;dx=%2;dy=%3").arg(m_round).arg(dx).arg(dy));
    // 外框不变也可能分栏互换（视频区变宽 / 列表变窄）：普通态收尾时左右 pane 与轮首不等
    // 就在此点出位置；跨轮恒定由判据按 summary 汇总
    if (m_plan.wants.last() == QLatin1String("normal") && exitPanes != m_roundEntryPanes)
        m_trace->anomaly(QStringLiteral("pane-drift;round=%1;entry=%2;exit=%3")
                             .arg(m_round)
                             .arg(paneText(m_roundEntryPanes))
                             .arg(paneText(exitPanes)));

    ++m_round;
    if (m_round > m_plan.rounds) {
        // 只有"回到普通态收尾"的剧本才拿末态比基座；收在 max / fs 的剧本本来就该变
        const QSize finalSize = m_main->size();
        if (m_plan.wants.last() == QLatin1String("normal") && finalSize != m_baseSize)
            m_trace->anomaly(QStringLiteral("final-size-mismatch;base=%1x%2;final=%3x%4")
                                 .arg(m_baseSize.width())
                                 .arg(m_baseSize.height())
                                 .arg(finalSize.width())
                                 .arg(finalSize.height()));
        endRun(QStringLiteral("green"));
        return;
    }
    m_trace->setPosition(m_round, 1);
    beginRound();
}

void WindowTraceDriver::endRun(const QString &status) {
    m_running = false;
    m_waiting = false;
    m_trace->finish(status,
                    QStringLiteral("scenario=%1;rounds=%2").arg(m_plan.name).arg(m_plan.rounds));
}
