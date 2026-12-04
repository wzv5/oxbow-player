#pragma once

// 窗口形态（根层，不依赖 ui/）。全屏与小窗是替代形态：视频铺满、面板收起的
// 覆盖式形态，退出回 base（Normal / Maximized），两者可互切、互切不改退路。
enum class WindowPlacement {
    Normal,
    Maximized,
    Fullscreen, // 协议态或手动几何，由后端分平台落
    Mini,
};
inline bool isAlternatePlacement(WindowPlacement placement) {
    return placement == WindowPlacement::Fullscreen || placement == WindowPlacement::Mini;
}
// 铺满屏面的形态（最大化 / 全屏）：自绘边框与边缘热区都不成立——两者都会把子控件贴在
// 窗口边缘的点击吃掉，小窗与普通态才有框和热区
inline bool fillsScreen(WindowPlacement placement) {
    return placement == WindowPlacement::Maximized || placement == WindowPlacement::Fullscreen;
}

// 主窗窗口态真相与动作面
class WindowStateHost {
  public:
    virtual ~WindowStateHost() = default;
    // 窗口形态的唯一出口
    virtual WindowPlacement placement() const = 0;
    virtual double videoRatio() const = 0;
    virtual void toggleMaximizeRestore() = 0;
    // 原生全屏按钮的请求入口（N139：mac 后端须对齐产品形态）
    virtual void requestAlternatePlacement(WindowPlacement target) = 0;

    // 既有读点的便利读法
    bool fullscreen() const { return placement() == WindowPlacement::Fullscreen; }
    bool mini() const { return placement() == WindowPlacement::Mini; }
};
