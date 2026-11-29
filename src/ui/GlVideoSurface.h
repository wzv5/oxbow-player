#pragma once

#include <QOpenGLContext>

#include "VideoSurface.h"

class GlVideoSurface final : public VideoSurface {
  public:
    explicit GlVideoSurface(QWidget *parent = nullptr);
    ~GlVideoSurface() override;

    Backend backend() const override { return Backend::OpenGL; }
    WId nativeHandle() const override { return 0; }
    bool attach(mpv_handle *handle, WId nativeHandle) override;
    bool attachPending() const override;
    void detach() override;
    bool usesNativeWindow() const override { return false; }
    bool voOwnsInputSurface() const override { return false; }
    void resizeSurface(const QSize &devicePx) override;

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void handleContextLost(QOpenGLContext *lostContext = nullptr);

    class Impl;
    std::unique_ptr<Impl> m_impl;
};
