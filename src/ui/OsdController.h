#pragma once

#include "pch.h"

class MpvController;

// N113：OSD 两形态收口——MainWindow 决定「说什么」，本类决定「怎么显示」。通道：
// mpv overlay（osd-overlay 自绘 ASS，缺键默认）/ mpv show-text（跟随用户 --osd-*），
// 另有 Off 掐断插件自己的全部消息；三态都不改变 mpv 自身的 OSD
class OsdController : public QObject {
    Q_OBJECT
  public:
    enum class Mode { Off, Overlay, ShowText };
    // 同一条消息被多路信号触发时的合并取一，高者胜出
    enum class Priority { PlayPause, Stop, NowPlaying };

    OsdController(QWidget *hostWindow, QWidget *videoWidget, MpvController *controller);

    // "off" / "show-text" 精确匹配（先 trim、区分大小写），其余一律 Overlay（缺键默认；
    // 已废止的 "standalone" 也静默落此，不告警、不做迁移）
    static Mode modeFromIniValue(const QString &raw);

    // 同值零副作用；离开 Overlay 即停定时器并发 format=none 清除
    void setMode(Mode mode);
    // 小窗期（N68）：消息照收照丢、不补显——被抑制的消息不排队、退出后不恢复
    void setSuppressed(bool suppressed);
    void setVideoWidget(QWidget *videoWidget);

    void show(const QString &text);                     // 立即显示（空串按"清除"处理）
    void queue(Priority priority, const QString &text); // 同事件循环内合并，取优先级最高一条
    // move / resize 后调用：按新 res 重发正显示的那条（res 在下发那刻定死，尺寸
    // 变化不重发即被整条等比缩放）
    void reposition();

  private:
    void flush();
    // ——overlay 通道（osd-overlay，N113 §3）——
    void showOverlay(const QString &text); // 组装 ASS 并下发（按视频区逻辑尺寸定 res）
    void sendOverlay(const QString &text, int w, int h); // 下发并记本次 res（重发的比对基准）
    void clearOverlay();                                 // format=none 清除（同 id）

    QWidget *m_host = nullptr;             // 主窗：QObject 父 + 字体来源
    QWidget *m_videoWidget = nullptr;      // 视频区：overlay 通道取其逻辑尺寸
    MpvController *m_controller = nullptr; // 两条 mpv 命令通道（osd-overlay / show-text）
    Mode m_mode = Mode::Overlay;           // 缺键即此形态，与 restoreSettings 的读法同口径
    bool m_suppressed = false;
    QTimer *m_osdTimer = nullptr; // 2s 自动隐藏（只在 overlay 通道起）
    // ——帧合并去重：同事件循环内多信号折叠为一次显示——
    bool m_coalescePending = false;
    QString m_pendingNowPlaying;
    QString m_pendingStop;
    QString m_pendingPlayPause;
    // ——overlay 通道状态：res 在下发那刻定死，显示期内尺寸变化须按新 res 重发——
    bool m_overlayActive = false; // 有正显示的一条（定时器 / 离态清除即落假）
    QString m_overlayText;        // 正显示那条的原文，供重发复用
    int m_overlayResW = 0;        // 上次下发的 res，重发的比对基准
    int m_overlayResH = 0;
    // ASS \fs：按主窗字体的 (ascent + descent) / units_per_EM 折算（\fs 与 pt 不同尺），
    // 构造期算一次缓存——字体度量是常量，主窗字体运行期不变（全仓无改主窗 / 应用字体处）
    double m_overlayFontSize = 0;
};
