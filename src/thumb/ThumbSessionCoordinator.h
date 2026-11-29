#pragma once

#include "pch.h"

#include "VideoBackend.h"

class ChapterSlider;
class StreamRelay;
class ThumbEngine;
class ThumbWindow;

// N107/N188：缩略图会话状态与两条停机路径。shutdown() 异步收口，abortStartup() 同步收口
class ThumbSessionCoordinator : public QObject {
    Q_OBJECT
  public:
    explicit ThumbSessionCoordinator(ChapterSlider *slider, QWidget *mainWindow,
                                     std::shared_ptr<StreamRelay> relay, QObject *parent = nullptr);
    ~ThumbSessionCoordinator() override;

    // 视频面只按主窗实际后端建一份，attach 前下发
    void setBackend(Backend backend);

    // 返回 true 表示引擎已经停机，调用方应当场走退出出口；false 时等 stopped() 信号
    bool shutdown();
    void abortStartup();
    bool engineStopped() const { return m_engineStopped; }
    bool shutdownPending() const { return m_awaitingStop; }

    // 播放侧事实与会话控制
    void setEnabled(bool on);
    void setSource(const QString &path, bool allowed);
    void setDuration(double v);
    void setVideoSize(int w, int h);
    void invalidateSession();
    void notifyLeft();
    bool isSessionActive() const { return m_state == State::Active; }

  signals:
    // 正常停机的异步收口点：窗口已隐藏、引擎已无在飞会话
    void stopped();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    enum class State { Idle, DwellPending, Active };

    void handleSessionEnded(quint64 seq);
    void buildSession();
    void positionWindow(const QPoint &cursor);
    QRect hotBand() const;
    void stopThread();

    QThread *m_thread = nullptr;
    ThumbEngine *m_engine = nullptr;
    ThumbWindow *m_window = nullptr;
    ChapterSlider *m_slider = nullptr;
    QWidget *m_main = nullptr;
    QTimer *m_dwellTimer = nullptr;
    QTimer *m_graceTimer = nullptr;
    QTimer *m_pollTimer = nullptr;
    State m_state = State::Idle;
    quint64 m_sessionSeq = 0;
    bool m_enabled = true;  // INI 键 hoverThumbnail
    bool m_allowed = false; // 条目能力位（fileLoaded 一次性下发）
    bool m_shuttingDown = false;
    bool m_awaitingStop = false;
    bool m_engineStopped = false;
    QString m_sourcePath;
    double m_duration = 0.0;
    int m_videoW = 0;
    int m_videoH = 0;
};
