#pragma once

#include "pch.h"

class ActionManager;
class MainWindow;
class WindowStateHost;
class WindowTrace;

// N193：进程内驱动。按剧本表把窗口态推到 `want`，每步等"首事件门 + 静默窗 + 拍边界"
// 三条同时满足才取快照；到点没事件记 no-event、久不静默记 timeout——**宁可能看得见的
// 红，也不要安静地量错**。动作一律走产品公开入口（动作实例与 toggleMaximizeRestore），
// 不写私有成员、不绕过形态机。
class WindowTraceDriver : public QObject {
  public:
    WindowTraceDriver(WindowTrace *trace, MainWindow *main, ActionManager *actions,
                      QObject *parent = nullptr);

    void start();
    void tick();

  private:
    struct Plan {
        QString name;
        QStringList wants; // 每步的目标态：normal / max / fs / mini
        int rounds = 1;
        bool external = false; // 由外部驱动，本驱动只负责 ready 与预算
    };

    void loadPlan(const QString &scenario, int roundsOverride, int driftPx);
    QList<int> panesNow() const; // {左 pane, 播放列表}
    void beginRound();
    void issueStep();
    bool issueWant(const QString &want);
    void advance();
    void endRun(const QString &status);

    WindowTrace *m_trace = nullptr;
    MainWindow *m_main = nullptr;
    // 形态真相与最大化动作只经公开基类面取：MainWindow 里这几个 override 是私有的
    WindowStateHost *m_host = nullptr;
    ActionManager *m_actions = nullptr;

    Plan m_plan;
    int m_burstShots = 0; // burst 步型的连发数（剧本表带，与轮数各自独立）
    int m_round = 1;
    int m_index = 0;
    int m_driftPx = 0;
    QSize m_baseSize;

    bool m_running = false;
    bool m_waiting = false;
    bool m_finished = false;
    bool m_firstEventSeen = false;
    // Space 过渡期窗口不发事件，静默窗会被提前满足；在途时不判静默，收尾后重算起点
    bool m_holdSettle = false;
    qint64 m_settleFloorMs = 0;
    int m_exitTimeoutsSeen = 0; // 已落成 note 的兜底次数
    qint64 m_stepStartMs = 0;
    qint64 m_eventMarkSerial = 0;
    QSize m_roundEntrySize;
    QList<int> m_roundEntryPanes;
    QSize m_referenceExitSize; // 保比漂移基准：首轮末态
};
