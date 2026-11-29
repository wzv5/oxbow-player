#pragma once

#include "VideoSurface.h"

class WidVideoSurface final : public VideoSurface {
  public:
    explicit WidVideoSurface(QWidget *parent = nullptr);

    Backend backend() const override { return Backend::Wid; }
    WId nativeHandle() const override;
    bool attach(mpv_handle *handle, WId nativeHandle) override;
    void detach() override {}
    bool usesNativeWindow() const override { return true; }
    bool voOwnsInputSurface() const override { return true; }
};
