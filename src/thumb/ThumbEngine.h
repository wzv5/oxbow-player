#pragma once

#include "pch.h"

typedef struct mpv_handle mpv_handle;
class StreamRelay;
class VideoSurface;

// N107：缩略图第二 core 引擎，跑专属 QThread（mpv_command 阻塞，不能落 GUI 线程）。
// 一次悬停会话一套 core；GL 面的 attach/detach 会 blocking queued 等 GUI，会话在飞时
// GUI 不得 quit/wait 本线程。失败静默收场，以 sessionEnded() 告知 GUI。
class ThumbEngine : public QObject {
    Q_OBJECT
  public:
    // relay 为主 core 同一实例（端点表不随 handle 分份）；寿命归 MainWindow
    explicit ThumbEngine(std::shared_ptr<StreamRelay> relay, QObject *parent = nullptr);
    ~ThumbEngine() override; // 引擎线程收尾时执行，core 拆解不落 GUI 线程

  public slots:
    // seq 随 sessionEnded 带回；nativeHandle 由 GUI 线程按值传入，引擎线程不碰 QWidget；硬解恒关
    void startSession(quint64 seq, VideoSurface *surface, WId nativeHandle, bool x11Egl,
                      const QString &path, double startTime);
    // 悬停时刻推进。会话未在飞时为空操作。
    void seekTo(double time);
    // 会话结束。完成后带代次发 sessionEnded()；重复调用安全。
    void endSession();

  signals:
    // core 已拆完，GUI 侧才可处置宿主窗；按代次比对，迟到回执不得误杀新会话
    void sessionEnded(quint64 seq);
    void sessionStopped();

  private:
    void beginAttach();
    void finishStartup();
    void failSession();
    void teardownCore();
    bool loadFile(double startTime);
    void seekAbsolute(double time, bool exact);

    std::shared_ptr<StreamRelay> m_relay;
    mpv_handle *m_handle = nullptr;
    // 会话期借用的视频面，teardownCore 收口即清空
    VideoSurface *m_surface = nullptr;
    WId m_nativeHandle = 0; // GUI 线程在 show() 后按值传入，引擎线程不碰 QWidget
    bool m_surfaceAttached = false;
    bool m_loaded = false;
    quint64 m_seq = 0; // 在飞会话的代次，0 = 无
    QString m_path;
    double m_startTime = 0.0;        // loadfile 的起点；attach 待重试期间暂存
    double m_lastSeek = -1.0;        // 去抖基准：本场会话最后请求到的时刻
    QTimer *m_attachTimer = nullptr; // 合成 context 未就绪时的重问节拍（无上限）
    QTimer *m_drainTimer = nullptr;  // 事件队列排空节拍
    QTimer *m_exactTimer = nullptr;  // 静默后补精确 seek 的单次定时器
};
