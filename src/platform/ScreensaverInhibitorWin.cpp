#include "pch.h"

#include "Logging.h"
#include "ScreensaverInhibitor.h"

namespace {

// 抑制期间吞掉发往本进程顶层窗口的屏保 / 息屏系统命令。mpv 的 w32_common 只在自身
// 窗口过程里拦这两条命令，wid 嵌入下子窗收不到，故拦截落在 Qt 顶层窗所在线程。
class ScreensaverNativeFilter : public QObject, public QAbstractNativeEventFilter {
  public:
    explicit ScreensaverNativeFilter(const bool *inhibited) : m_inhibited(inhibited) {}
    ~ScreensaverNativeFilter() override {
        if (qApp)
            qApp->removeNativeEventFilter(this);
    }

    void install() {
        if (qApp)
            qApp->installNativeEventFilter(this);
    }

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override {
        if (!*m_inhibited || eventType != "windows_generic_MSG" || !message)
            return false;
        const auto *msg = static_cast<MSG *>(message);
        if (msg->message != WM_SYSCOMMAND)
            return false;
        const WPARAM command = msg->wParam & 0xFFF0;
        if (command != SC_SCREENSAVE && command != SC_MONITORPOWER)
            return false;
        if (result)
            *result = 0;
        return true;
    }

  private:
    const bool *m_inhibited;
};

} // namespace

struct ScreensaverInhibitorImpl {
    bool inhibited = false;
    std::unique_ptr<ScreensaverNativeFilter> filter;
};

ScreensaverInhibitor::ScreensaverInhibitor(QWidget *hostWindow)
    : QObject(hostWindow), m_impl(std::make_unique<ScreensaverInhibitorImpl>()) {
    m_impl->filter = std::make_unique<ScreensaverNativeFilter>(&m_impl->inhibited);
    m_impl->filter->install();
}

ScreensaverInhibitor::~ScreensaverInhibitor() { setInhibited(false); }

void ScreensaverInhibitor::setInhibited(bool inhibited) {
    if (m_impl->inhibited == inhibited)
        return;
    m_impl->inhibited = inhibited;
    // 执行状态按线程记账，开关都在 GUI 线程；失败只记日志，原生过滤器仍独立生效
    const EXECUTION_STATE previous =
        inhibited
            ? SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED)
            : SetThreadExecutionState(ES_CONTINUOUS);
    if (previous == 0)
        OXBOW_LOG_WARNING() << "screensaver: SetThreadExecutionState failed";
}
