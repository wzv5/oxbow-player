#include "pch.h"

#include "WindowTraceDriver.h"

#include "ActionManager.h"
#include "Logging.h"
#include "MainWindow.h"
#include "WindowTrace.h"
#include "platform/PlatformUtil.h"

namespace {

constexpr int kFirstEventTimeoutMs = 1500;
constexpr int kQuietMs = 400;
constexpr int kStepTimeoutMs = 4000;
constexpr qint64 kScenarioBudgetMs = 90000;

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

void WindowTraceDriver::loadPlan(const QString &scenario, int roundsOverride, int driftPx) {
    m_driftPx = driftPx;
    if (scenario == QLatin1String("cover-seq")) {
        m_plan = {scenario,
                  {QStringLiteral("max"), QStringLiteral("fs"), QStringLiteral("max"),
                   QStringLiteral("normal")},
                  1,
                  false};
    } else if (scenario == QLatin1String("cover-max")) {
        m_plan = {scenario,
                  {QStringLiteral("max"), QStringLiteral("fs"), QStringLiteral("max"),
                   QStringLiteral("fs"), QStringLiteral("max"), QStringLiteral("normal")},
                  1,
                  false};
    } else if (scenario == QLatin1String("max-mini")) {
        m_plan = {scenario,
                  {QStringLiteral("max"), QStringLiteral("mini"), QStringLiteral("max")},
                  20,
                  false};
    } else if (scenario == QLatin1String("fs-mini")) {
        m_plan = {scenario,
                  {QStringLiteral("fs"), QStringLiteral("mini"), QStringLiteral("fs"),
                   QStringLiteral("normal")},
                  10,
                  false};
    } else if (scenario == QLatin1String("max-fs-mini")) {
        m_plan = {scenario,
                  {QStringLiteral("max"), QStringLiteral("fs"), QStringLiteral("mini"),
                   QStringLiteral("max"), QStringLiteral("normal")},
                  10,
                  false};
    } else if (scenario == QLatin1String("none-mini-fs")) {
        m_plan = {scenario,
                  {QStringLiteral("mini"), QStringLiteral("fs"), QStringLiteral("normal")},
                  10,
                  false};
    } else if (scenario == QLatin1String("press-mini") || scenario == QLatin1String("mini-drag")) {
        // 起点由产品自己建立（外部脚本摆不出小窗），之后的施压 / 拖拽交给外部
        m_plan = {scenario, {QStringLiteral("mini")}, 1, true};
    } else {
        // press-cover / title-* ：进入替身只守预算，矩形与指针全由外部脚本发
        m_plan = {scenario, {}, 1, true};
    }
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
    m_index = 0;
    m_trace->setPosition(m_round, m_index + 1);
    issueStep();
}

void WindowTraceDriver::issueStep() {
    const QString want = m_plan.wants.at(m_index);
    m_stepStartMs = m_trace->nowMs();
    m_eventMarkSerial = m_trace->eventSerial();
    m_firstEventSeen = false;
    m_waiting = true;
    m_trace->beginStep(QStringLiteral("want:%1").arg(want), {}, want);
    if (!issueWant(want)) {
        // 已在目标态：没有动作就没有事件，等首事件只会空耗一轮。直接按落定收口
        m_trace->note(QStringLiteral("no-op;want=%1;step=%2").arg(want).arg(m_index + 1));
        advance();
    }
}

bool WindowTraceDriver::issueWant(const QString &want) {
    // 一律走产品入口：全屏 / 小窗是动作实例，最大化与还原是 WindowStateHost 的统一动作
    const bool fs = m_host->fullscreen();
    const bool mini = m_host->mini();
    const bool maxed = m_main->windowState().testFlag(Qt::WindowMaximized);
    bool acted = false;

    if (want == QLatin1String("normal")) {
        if (fs) {
            m_actions->action(ActionManager::Id::Fullscreen)->trigger();
            acted = true;
        }
        if (mini) {
            m_actions->action(ActionManager::Id::MiniWindow)->trigger();
            acted = true;
        }
        if (maxed) {
            m_host->toggleMaximizeRestore();
            acted = true;
        }
        return acted;
    }
    if (want == QLatin1String("max")) {
        if (fs) {
            m_actions->action(ActionManager::Id::Fullscreen)->trigger();
            acted = true;
        }
        if (mini) {
            m_actions->action(ActionManager::Id::MiniWindow)->trigger();
            acted = true;
        }
        if (!m_main->windowState().testFlag(Qt::WindowMaximized)) {
            m_host->toggleMaximizeRestore();
            acted = true;
        }
        return acted;
    }
    if (want == QLatin1String("fs")) {
        if (mini) {
            m_actions->action(ActionManager::Id::MiniWindow)->trigger();
            acted = true;
        }
        if (!fs) {
            m_actions->action(ActionManager::Id::Fullscreen)->trigger();
            acted = true;
        }
        return acted;
    }
    if (want == QLatin1String("mini")) {
        if (!mini) {
            m_actions->action(ActionManager::Id::MiniWindow)->trigger();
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
    if (!m_waiting)
        return;

    const quint64 serial = m_trace->eventSerial();
    if (!m_firstEventSeen && serial > m_eventMarkSerial)
        m_firstEventSeen = true;

    if (!m_firstEventSeen && now - m_stepStartMs > kFirstEventTimeoutMs) {
        m_trace->noEvent(QStringLiteral("first-event-timeout;want=%1;step=%2")
                             .arg(m_plan.wants.at(m_index))
                             .arg(m_index + 1));
        advance();
        return;
    }
    if (m_firstEventSeen) {
        const qint64 quietFor = now - m_trace->lastEventMs();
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
    const QString cover = m_trace->coverNow();
    if (cover != want)
        m_trace->anomaly(QStringLiteral("cover-mismatch;want=%1;cover=%2;step=%3")
                             .arg(want)
                             .arg(cover)
                             .arg(m_index + 1));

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
    if (!m_referenceExitSize.isValid())
        m_referenceExitSize = exitSize;
    const int dx = exitSize.width() - m_referenceExitSize.width();
    const int dy = exitSize.height() - m_referenceExitSize.height();
    m_trace->summary(QStringLiteral("round=%1;entry=%2x%3;exit=%4x%5;dx=%6;dy=%7;beats=%8;"
                                    "events=%9")
                         .arg(m_round)
                         .arg(m_roundEntrySize.width())
                         .arg(m_roundEntrySize.height())
                         .arg(exitSize.width())
                         .arg(exitSize.height())
                         .arg(dx)
                         .arg(dy)
                         .arg(m_trace->beat())
                         .arg(m_trace->eventSerial()));
    if (dx != 0 || dy != 0)
        m_trace->anomaly(
            QStringLiteral("round-drift;round=%1;dx=%2;dy=%3").arg(m_round).arg(dx).arg(dy));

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
