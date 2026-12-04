#pragma once

#include "pch.h"

#include "ui/VideoSurface.h"

// N107 缩略图宿主：第二 core 的画面渲染进内层视频面。形态随视频面定形（N191）：wid 支是
// 顶层工具窗，OpenGL 支是主窗内普通子件；两支都不设 WA_NativeWindow，免得主窗 native
// 兄弟传染。
class ThumbWindow : public QWidget {
  public:
    // 形态在构造期定案：转形态会销毁已兑现的原生窗，落在主窗激活之后会打掉整条激活链
    ThumbWindow(QWidget *parent, Backend backend);

    VideoSurface *videoSurface() const { return m_videoSurface; }

  private:
    VideoSurface *m_videoSurface = nullptr;
};
