#pragma once

#include "pch.h"

#include "TraceNative.h"

class MainWindow;
class ActionManager;
class WindowStateHost;
class WindowTraceDriver;

// N193：窗口轨迹记录器。只做三件事——挂原生事件过滤器、在拍边界上读一次只读探针、
// 把每行写进 CSV。它不改任何状态，也不阻塞事件循环。
//
// 一行一条、写入即 flush：轨迹的用途是"红的时候能回看"，进程被硬杀的现场也得留全。
// 阈值固定写死（首事件 1500ms / 静默 400ms / 单步 4000ms / 场景 90s），不开放配置。
class WindowTrace : public QObject {
    Q_OBJECT

  public:
    // 装配入口：环境变量 OXBOW_WINTRACE 缺省时不构造任何对象（ON 构建的运行时开关）。
    // 返回的对象挂主窗名下，随主窗析构
    static WindowTrace *attach(MainWindow *main, ActionManager *actions);

    ~WindowTrace() override;

    // ---- 驱动读侧 ----
    qint64 nowMs() const;        // 自 attach 起的单调毫秒（派发时刻）
    int beat() const;            // aboutToBlock 计数
    quint64 eventSerial() const; // 已落盘的事件行累计（驱动判"这一步有没有事件"）
    qint64 lastEventMs() const;
    int lastEventBeat() const;
    QString coverNow() const { return m_cover; }

    // ---- 驱动写侧 ----
    void setPosition(int round, int step);
    void beginStep(const QString &action, const QString &arg, const QString &want);
    void settleStep(const QString &want);
    void noEvent(const QString &reason);
    void timeoutStep();
    void note(const QString &detail);
    void summary(const QString &detail);
    void anomaly(const QString &detail);
    void finish(const QString &status, const QString &detail = QString());
    void abort(const QString &reason);

    // 当前位置与场景名（驱动写 summary 用）
    QString scenarioName() const { return m_scenario; }
    int round() const { return m_round; }
    int step() const { return m_step; }

    // ---- 供驱动/脚本查询的一次性快照 ----
    TraceNativeSnapshot snapshot() const;

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    WindowTrace(MainWindow *main, ActionManager *actions);

    void openTraceFile();
    void writeSessionRow();
    void writeReadyRow();
    void onTick();
    void pollCommandFile();
    void flushNativeQueue();
    void refreshDerived();
    void writeRow(const QString &row, const QString &source, const QString &action,
                  const QString &arg, const QString &want, const QRect &rawRect, int spontaneous,
                  const QString &detail);

    MainWindow *m_main = nullptr;
    // 形态真相与倍率走 WindowStateHost 基类接口：MainWindow 里这几个 override 是私有的，
    // 记录器只经公开的基类面读，不碰私有成员
    WindowStateHost *m_host = nullptr;
    ActionManager *m_actions = nullptr;
    WindowTraceDriver *m_driver = nullptr;

    QFile m_file;
    QString m_tracePath;
    QString m_cmdPath;
    QElapsedTimer m_clock;
    QDateTime m_startWall;
    QTimer m_tick;
    int m_beat = 0;
    int m_round = 0;
    int m_step = 0;

    quint64 m_eventSerial = 0;
    qint64 m_lastEventMs = 0;
    int m_lastEventBeat = 0;

    QString m_scenario;
    QString m_cover;
    QString m_lastCover;
    QRect m_lastGeo;
    QRect m_lastSizeProbe;
    int m_lastNatMask = -1;
    QSize m_initialSize;
    bool m_readyWritten = false;
    bool m_showSeen = false;
    bool m_finished = false;

    quint64 m_cmdReadPos = 0;
    QList<TraceNativeEvent> m_pendingNative;
    bool m_nativeFlushScheduled = false;
};
