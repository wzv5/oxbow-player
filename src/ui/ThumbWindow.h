#pragma once

#include "pch.h"

#include "ui/VideoSurface.h"

// N107 缩略图宿主：第二 core 的画面渲染进内层视频面（N188：wid 原生子窗／OpenGL 合成面）。
// 形态随视频面定形（N191）：wid 支是顶层工具窗（无框、不进任务栏、不取焦点，原生句柄由
// 内层 WidVideoSurface 提供），OpenGL 支是主窗内普通子件；两支都不设 WA_NativeWindow，
// 免得触发主窗 native 兄弟传染。视频面按主窗实际后端建一份，建不出则不显示缩略图。
class ThumbWindow : public QWidget {
  public:
    explicit ThumbWindow(QWidget *parent);

    VideoSurface *videoSurface() const { return m_videoSurface; }
    // 重复调用先收旧面；宿主形态随本次后端一并定形
    void setBackend(Backend backend);

  private:
    // 由 Qt 父子树持有
    VideoSurface *m_videoSurface = nullptr;
};
