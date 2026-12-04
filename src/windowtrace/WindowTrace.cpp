#include "pch.h"

#include "WindowTrace.h"

#include "ActionManager.h"
#include "Logging.h"
#include "MainWindow.h"
#include "TraceTable.h"
#include "WindowStateHost.h"
#include "WindowTraceDriver.h"
#include "platform/PlatformUtil.h"

#include <QAbstractEventDispatcher>
#include <QScreen>

namespace {

// 阈值写死：这四条是判据的一部分，不是可调参数（可调就等于没有判据）
constexpr int kFirstEventTimeoutMs = 1500;
constexpr int kQuietMs = 400;
constexpr int kStepTimeoutMs = 4000;
constexpr qint64 kScenarioBudgetMs = 90000;
constexpr int kTickMs = 25;

QString envValue(const char *key) { return qEnvironmentVariable(key); }

// mac 没有 XDG 会话类型：按平台名落固定值，别让它恒为 unknown
QString sessionName() {
    if (QGuiApplication::platformName() == QLatin1String("cocoa"))
        return QStringLiteral("macos");
    return envValue("XDG_SESSION_TYPE").isEmpty() ? QStringLiteral("unknown")
                                                  : envValue("XDG_SESSION_TYPE");
}

} // namespace

WindowTrace *WindowTrace::attach(MainWindow *main, ActionManager *actions) {
    if (envValue("OXBOW_WINTRACE").trimmed().isEmpty())
        return nullptr;
    auto *trace = new WindowTrace(main, actions);
    main->installEventFilter(trace);
    // 子控件观测面：Enter/Leave 由 QWidgetWindow 按“鼠标下的控件到共同祖先”派发，
    // 顶层窗本身不在链上——窗口悬停是否恢复只能从控件侧看见
    qApp->installEventFilter(trace);
    QObject::connect(QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::aboutToBlock,
                     trace, [trace] { ++trace->m_beat; });
    TraceNative::install([trace](const TraceNativeEvent &event) {
        trace->m_pendingNative.append(event);
        if (trace->m_nativeFlushScheduled)
            return;
        trace->m_nativeFlushScheduled = true;
        QMetaObject::invokeMethod(
            trace,
            [trace] {
                trace->m_nativeFlushScheduled = false;
                trace->flushNativeQueue();
            },
            Qt::QueuedConnection);
    });
    return trace;
}

WindowTrace::WindowTrace(MainWindow *main, ActionManager *actions)
    : QObject(main), m_main(main), m_host(main), m_actions(actions) {
    m_clock.start();
    m_startWall = QDateTime::currentDateTime();

    const QString spec = envValue("OXBOW_WINTRACE").trimmed();
    QStringList parts = spec.split(',', Qt::SkipEmptyParts);
    m_scenario = parts.isEmpty() ? QStringLiteral("record") : parts.first().trimmed();
    if (m_scenario.isEmpty())
        m_scenario = QStringLiteral("record");

    openTraceFile();
    writeSessionRow();

    connect(&m_tick, &QTimer::timeout, this, &WindowTrace::onTick);
    m_tick.start(kTickMs);

    if (m_scenario != QLatin1String("record"))
        m_driver = new WindowTraceDriver(this, main, actions, this);

    OXBOW_LOG_INFO() << "wintrace attached scenario=" << m_scenario << "trace=" << m_tracePath;
}

WindowTrace::~WindowTrace() {
    TraceNative::uninstall();
    if (QCoreApplication::instance())
        QCoreApplication::instance()->removeEventFilter(this);
    if (m_file.isOpen())
        m_file.close();
}

qint64 WindowTrace::nowMs() const { return m_clock.elapsed(); }

int WindowTrace::beat() const { return m_beat; }

quint64 WindowTrace::eventSerial() const { return m_eventSerial; }

qint64 WindowTrace::lastEventMs() const { return m_lastEventMs; }

int WindowTrace::lastEventBeat() const { return m_lastEventBeat; }

void WindowTrace::setPosition(int round, int step) {
    m_round = round;
    m_step = step;
}

void WindowTrace::openTraceFile() {
    const QString configured = envValue("OXBOW_WINTRACE_TRACE").trimmed();
    m_tracePath =
        configured.isEmpty()
            ? QDir::tempPath() +
                  QStringLiteral("/oxbow-wintrace.%1.csv").arg(QCoreApplication::applicationPid())
            : configured;
    m_cmdPath = m_tracePath + QStringLiteral(".cmd");

    QDir().mkpath(QFileInfo(m_tracePath).absolutePath());
    m_file.setFileName(m_tracePath);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        OXBOW_LOG_ERROR() << "wintrace cannot open trace" << m_tracePath << m_file.errorString();
        return;
    }
    m_file.write(TraceTable::header());
    m_file.write("\n");
    m_file.flush();
}

void WindowTrace::writeSessionRow() {
    const QString detail =
        QStringLiteral("platform=%1;session=%2;pid=%3;version=%4;screen=%5;dpr=%6;trace=%7;"
                       "thresholds=%8/%9/%10;budget=%11")
            .arg(QGuiApplication::platformName())
            .arg(sessionName())
            .arg(QCoreApplication::applicationPid())
            .arg(QCoreApplication::applicationVersion())
            .arg(TraceTable::rect(m_main->screen() ? m_main->screen()->geometry() : QRect()))
            .arg(m_main->devicePixelRatioF())
            .arg(m_tracePath)
            .arg(kFirstEventTimeoutMs)
            .arg(kQuietMs)
            .arg(kStepTimeoutMs)
            .arg(kScenarioBudgetMs);
    writeRow(QStringLiteral("session"), QStringLiteral("trace"), {}, {}, {}, QRect(), -1, detail);
}

void WindowTrace::writeReadyRow() {
    if (m_readyWritten)
        return;
    m_readyWritten = true;
    m_initialSize = m_main->size();
    const QString detail =
        QStringLiteral("wid=%1;geo=%2;frame=%3;screen=%4;scenario=%5;"
                       "video=%6;mini=%7;fullscreen=%8")
            .arg(quintptr(m_main->winId()))
            .arg(TraceTable::rect(m_main->geometry()))
            .arg(TraceTable::rect(m_main->frameGeometry()))
            .arg(TraceTable::rect(m_main->screen() ? m_main->screen()->availableGeometry()
                                                   : QRect()))
            .arg(m_scenario)
            .arg(m_host->videoRatio())
            .arg(m_host->mini() ? 1 : 0)
            .arg(m_host->fullscreen() ? 1 : 0);
    writeRow(QStringLiteral("ready"), QStringLiteral("qt"), {}, {}, {}, QRect(), -1, detail);
    if (m_driver)
        m_driver->start();
}

bool WindowTrace::eventFilter(QObject *watched, QEvent *event) {
    if (m_finished)
        return QObject::eventFilter(watched, event);
    if (watched != m_main) {
        // 子控件侧：Qt 的 Enter/Leave 只发给鼠标下的控件（链到共同祖先为止，不含
        // 顶层窗），按下 / 松开同理。悬停失效类问题全靠这几行判定：拖完边之后既
        // 没有 enter 也没有 release，就说明客户端确实没再收到鼠标
        auto *w = qobject_cast<QWidget *>(watched);
        if (!w || w->window() != m_main)
            return QObject::eventFilter(watched, event);
        QString action;
        QString detail =
            QStringLiteral("widget=%1").arg(QString::fromLatin1(w->metaObject()->className()));
        switch (event->type()) {
        case QEvent::Enter:
            action = QStringLiteral("enter");
            break;
        case QEvent::Leave:
            action = QStringLiteral("leave");
            break;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease: {
            const auto *me = static_cast<QMouseEvent *>(event);
            action = event->type() == QEvent::MouseButtonPress ? QStringLiteral("press")
                                                               : QStringLiteral("release");
            detail += QStringLiteral(";button=%1").arg(int(me->button()));
            break;
        }
        default:
            return QObject::eventFilter(watched, event);
        }
        refreshDerived();
        writeRow(QStringLiteral("pointer"), QStringLiteral("qt"), action, {}, {}, QRect(),
                 event->spontaneous() ? 1 : 0, detail);
        return false;
    }

    QString action;
    QString source = QStringLiteral("qt");
    const int spontaneous = event->spontaneous() ? 1 : 0;
    switch (event->type()) {
    case QEvent::Show:
        if (!m_showSeen) {
            m_showSeen = true;
            QTimer::singleShot(kQuietMs, this, [this] { writeReadyRow(); });
        }
        return false;
    case QEvent::Resize:
        action = QStringLiteral("resize");
        break;
    case QEvent::Move:
        action = QStringLiteral("move");
        break;
    case QEvent::WindowStateChange:
        action = QStringLiteral("state");
        break;
    case QEvent::ActivationChange:
        action = QStringLiteral("activate");
        break;
    // 真 X 会话下 WM 接管边缘缩放后，客户端收不到 ButtonRelease，Qt 的
    // mousePressWindow 一直挂着、拒收 EnterNotify，窗口对悬停失去反应直到下次点击。
    // 这两行是“还收不收到进入 / 离开”的唯一观测面（UI 侧没有别的出口）
    case QEvent::Enter:
        action = QStringLiteral("enter");
        break;
    case QEvent::Leave:
        action = QStringLiteral("leave");
        break;
    case QEvent::Hide:
        action = QStringLiteral("hide");
        break;
    default:
        return QObject::eventFilter(watched, event);
    }

    refreshDerived();
    writeRow(QStringLiteral("event"), source, action, {}, {}, QRect(), spontaneous, {});
    return false;
}

void WindowTrace::flushNativeQueue() {
    if (m_pendingNative.isEmpty() || m_finished)
        return;
    const quintptr mainWin = quintptr(m_main->winId());
    QList<TraceNativeEvent> batch;
    batch.swap(m_pendingNative);

    for (const TraceNativeEvent &event : batch) {
        if (event.window != mainWin)
            continue;
        QString action;
        switch (event.kind) {
        case TraceNativeEvent::Sizing:
            action = QStringLiteral("sizing");
            break;
        case TraceNativeEvent::PositionChanging:
            action = QStringLiteral("positionchanging");
            break;
        case TraceNativeEvent::SizeChanged:
            action = QStringLiteral("size");
            break;
        case TraceNativeEvent::Activate:
            action = QStringLiteral("activate");
            break;
        case TraceNativeEvent::Configure:
            action = QStringLiteral("configure");
            break;
        case TraceNativeEvent::Property:
            action = QStringLiteral("property");
            break;
        default:
            continue;
        }
        // 属性行只在掩码真的变了才落：_NET_WM_STATE 每次客户端刷新都会发通知，
        // 全记下来只会把轨迹淹掉
        if (event.kind == TraceNativeEvent::Property) {
            const int mask = snapshot().netWmState.mask;
            if (mask == m_lastNatMask)
                continue;
            m_lastNatMask = mask;
        }
        const QString source =
            Platform::isNativeWayland() ? QStringLiteral("qt") : QStringLiteral("xcb");
        refreshDerived();
        writeRow(QStringLiteral("event"), source, action, {}, {}, event.rawRect, -1, {});
    }
}

void WindowTrace::onTick() {
    if (m_finished)
        return;
    pollCommandFile();
    refreshDerived();
    if (m_driver)
        m_driver->tick();
}

void WindowTrace::pollCommandFile() {
    QFile cmd(m_cmdPath);
    if (!cmd.exists() || !cmd.open(QIODevice::ReadOnly | QIODevice::Text))
        return;
    if (cmd.size() < qint64(m_cmdReadPos)) // 文件被重写：从头再来
        m_cmdReadPos = 0;
    if (!cmd.seek(qint64(m_cmdReadPos)))
        return;
    const QString block = QString::fromUtf8(cmd.readAll());
    m_cmdReadPos = quint64(cmd.pos());
    cmd.close();

    const QStringList lines = block.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith(QLatin1String("done="))) {
            finish(line.mid(5).trimmed());
            continue;
        }
        if (line == QLatin1String("quit=1")) {
            finish(QStringLiteral("quit"));
            continue;
        }
        note(line);
    }
}

void WindowTrace::refreshDerived() {
    // 形态派生读产品形态，不认 Qt 窗口位
    switch (m_host->placement()) {
    case WindowPlacement::Fullscreen:
        m_cover = QStringLiteral("fs");
        break;
    case WindowPlacement::Mini:
        m_cover = QStringLiteral("mini");
        break;
    case WindowPlacement::Maximized:
        m_cover = QStringLiteral("max");
        break;
    case WindowPlacement::Normal:
        m_cover = QStringLiteral("normal");
        break;
    }
    m_lastCover = m_cover;
}

TraceNativeSnapshot WindowTrace::snapshot() const {
    return TraceNative::probe(quintptr(m_main->winId()));
}

void WindowTrace::beginStep(const QString &action, const QString &arg, const QString &want) {
    refreshDerived();
    writeRow(QStringLiteral("request"), QStringLiteral("driver"), action, arg, want, QRect(), -1,
             {});
}

void WindowTrace::settleStep(const QString &want) {
    refreshDerived();
    writeRow(QStringLiteral("settle"), QStringLiteral("driver"), {}, {}, want, QRect(), -1, {});
}

void WindowTrace::noEvent(const QString &reason) {
    writeRow(QStringLiteral("no-event"), QStringLiteral("driver"), {}, {}, {}, QRect(), -1, reason);
}

void WindowTrace::timeoutStep() {
    writeRow(QStringLiteral("timeout"), QStringLiteral("driver"), {}, {}, {}, QRect(), -1, {});
}

void WindowTrace::note(const QString &detail) {
    refreshDerived();
    writeRow(QStringLiteral("note"), QStringLiteral("driver"), {}, {}, {}, QRect(), -1, detail);
}

void WindowTrace::summary(const QString &detail) {
    refreshDerived();
    writeRow(QStringLiteral("summary"), QStringLiteral("driver"), {}, {}, {}, QRect(), -1, detail);
}

void WindowTrace::anomaly(const QString &detail) {
    writeRow(QStringLiteral("anomaly"), QStringLiteral("driver"), {}, {}, {}, QRect(), -1, detail);
}

void WindowTrace::finish(const QString &status, const QString &detail) {
    if (m_finished)
        return;
    m_finished = true;
    if (m_tick.isActive())
        m_tick.stop();
    writeRow(QStringLiteral("done"), QStringLiteral("driver"), {}, {}, {}, QRect(), -1,
             detail.isEmpty() ? QStringLiteral("status=%1").arg(status) : detail);
    if (envValue("OXBOW_WINTRACE").contains(QLatin1String("quit=1")))
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
}

void WindowTrace::abort(const QString &reason) {
    writeRow(QStringLiteral("abort"), QStringLiteral("driver"), {}, {}, {}, QRect(), -1, reason);
    finish(QStringLiteral("abort"));
}

void WindowTrace::writeRow(const QString &row, const QString &source, const QString &action,
                           const QString &arg, const QString &want, const QRect &rawRect,
                           int spontaneous, const QString &detail) {
    if (!m_file.isOpen())
        return;

    const bool needNative = row == QLatin1String("request") || row == QLatin1String("settle") ||
                            row == QLatin1String("ready") || row == QLatin1String("summary") ||
                            row == QLatin1String("done") || row == QLatin1String("session");
    const TraceNativeSnapshot snap = needNative ? snapshot() : TraceNativeSnapshot();

    const QRect normalGeo = m_main->normalGeometry();
    const QRect screenGeo = m_main->screen() ? m_main->screen()->availableGeometry() : QRect();

    QStringList fields;
    fields << row << QString::number(QDateTime::currentMSecsSinceEpoch())
           << QString::number(nowMs()) << QString::number(m_beat) << TraceTable::field(m_scenario)
           << QString::number(m_round) << QString::number(m_step) << TraceTable::field(action)
           << TraceTable::field(arg) << TraceTable::field(want) << TraceTable::rect(rawRect)
           << TraceTable::field(source) << TraceTable::field(m_cover)
           << QString::number(int(m_main->windowState())) << TraceTable::rect(m_main->geometry())
           << TraceTable::rect(m_main->frameGeometry()) << TraceTable::rect(normalGeo)
           << TraceTable::rect(screenGeo) << TraceTable::number(m_main->devicePixelRatioF(), 2)
           << (spontaneous < 0 ? QString() : QString::number(spontaneous))
           << QString::number(m_main->isMinimized() ? 1 : 0)
           << (needNative && snap.valid ? QString::number(snap.zoomed) : QString())
           << (needNative && snap.valid ? QString::number(snap.showCmd) : QString())
           << (needNative && snap.valid ? TraceTable::rect(snap.rcNormal) : QString())
           << (needNative && snap.valid ? QString::number(snap.netWmState.mask) : QString())
           << (needNative && snap.valid ? TraceTable::rect(snap.frameExtent) : QString())
           << TraceTable::number(m_host->videoRatio(), 4) << TraceTable::field(detail);

    m_file.write(fields.join(QLatin1Char(',')).toUtf8());
    m_file.write("\n");
    m_file.flush();
    if (row == QLatin1String("event")) {
        ++m_eventSerial;
        m_lastEventMs = nowMs();
        m_lastEventBeat = m_beat;
    }
}
