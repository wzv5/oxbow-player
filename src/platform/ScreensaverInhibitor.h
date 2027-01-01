#pragma once

#include "pch.h"

struct ScreensaverInhibitorImpl;

// N245：屏保抑制判据，口径与 mpv 的 update_screensaver_state 等价
namespace Screensaver {

inline bool shouldInhibit(const QString &stopScreensaver, bool coreIdle) {
    if (stopScreensaver == QLatin1String("always"))
        return true;
    if (stopScreensaver == QLatin1String("no"))
        return false;
    return !coreIdle;
}

} // namespace Screensaver

// 构造时安装平台机制、析构释放，setInhibited 幂等；所有方法只在 GUI 线程调用。
class ScreensaverInhibitor : public QObject {
  public:
    explicit ScreensaverInhibitor(QWidget *hostWindow);
    ~ScreensaverInhibitor() override;

    void setInhibited(bool inhibited);

  private:
    std::unique_ptr<ScreensaverInhibitorImpl> m_impl;
};
