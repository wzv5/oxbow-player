#pragma once

#include "pch.h"

#include "VideoBackend.h"

struct mpv_handle;

// N188：attach 未就绪的重试节拍（pending 不是失败，不设上限）
inline constexpr int kAttachRetryIntervalMs = 16;

struct AttachOutcome {
    bool attached = false;
    bool pending = false;
};

class VideoSurface;

// 在 GUI 线程调用：一次 attach 尝试，把"未就绪"与"失败"分家
AttachOutcome attachSurface(VideoSurface *surface, mpv_handle *handle, WId nativeHandle);

// 视频呈现面（N188）：指针移动／离开按后端来源层归口成两个信号
class VideoSurface : public QWidget {
    Q_OBJECT
  public:
    explicit VideoSurface(QWidget *parent = nullptr);
    ~VideoSurface() override = default;

    virtual Backend backend() const = 0;
    virtual WId nativeHandle() const = 0;
    virtual bool attach(mpv_handle *handle, WId nativeHandle) = 0;
    // attach 返回 false 且本方法为真：合成 context 尚未就绪，不是失败事务
    virtual bool attachPending() const { return false; }
    virtual void detach() = 0;
    virtual bool usesNativeWindow() const = 0;
    // mpv 那一侧是否有自己的输入面：有则插件不再代投鼠标
    virtual bool voOwnsInputSurface() const = 0;
    virtual void resizeSurface(const QSize &devicePx) {}

  signals:
    // pos 为视频区内局部坐标，与 mpv mouse 命令同基准
    void pointerMove(const QPointF &pos);
    void pointerLeave();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

  private:
    // 原生支的指针源窗口；合成支恒空
    QPointer<QWindow> m_pointerSource;
};

// 建出的面归 parent 的 Qt 父子树，调用方只借不拥有，不 delete
VideoSurface *createVideoSurface(QWidget *parent, Backend backend);
