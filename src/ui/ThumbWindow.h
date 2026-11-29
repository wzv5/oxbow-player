#pragma once

#include "pch.h"

#include "ui/VideoSurface.h"

// N107 缩略图宿主窗：第二 core 的画面渲染进内层视频面（N188：wid 原生子窗／OpenGL 合成面）。
// 顶层工具窗无框、不进任务栏、不取焦点；背景置黑、WA_NativeWindow 预先原生化整条链
// （wid 支要 HWND，且必须早于 loadfile）。视频面按主窗实际后端建一份，建不出则不显示缩略图。
class ThumbWindow : public QWidget {
  public:
    explicit ThumbWindow(QWidget *parent);

    VideoSurface *videoSurface() const { return m_videoSurface; }
    // 重复调用时先收旧面
    void setBackend(Backend backend);

  private:
    // 由 Qt 父子树持有
    VideoSurface *m_videoSurface = nullptr;
};
