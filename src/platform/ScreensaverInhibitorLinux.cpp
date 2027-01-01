#include "pch.h"

#include "Logging.h"
#include "ScreensaverInhibitor.h"

#include <QtDBus/QDBusConnection>
#include <QtDBus/QDBusMessage>
#include <QtDBus/QDBusPendingCallWatcher>

namespace {

constexpr auto kInhibitGnomeIdle = 8u; // 只禁空闲：与 mpv 只停屏保 / 熄屏的口径一致，不拦挂起

QString appName() { return QStringLiteral("oxbow-player"); }

// 桌面抑制列表会展示该串；固定英文，避免译文缺失或编码差异导致显示异常
QString inhibitReason() { return QStringLiteral("Playing media"); }

} // namespace

struct ScreensaverInhibitorImpl {
    enum class Backend { None, FreeDesktop, Gnome };

    bool inhibited = false;
    bool inhibitInFlight = false;
    Backend activeBackend = Backend::None;
    uint activeCookie = 0;

    void requestInhibit(ScreensaverInhibitor *owner);
    void sendInhibit(ScreensaverInhibitor *owner, Backend backend);
    void handleInhibitReply(ScreensaverInhibitor *owner, Backend backend,
                            const QDBusMessage &reply);
    void sendUninhibit(ScreensaverInhibitor *owner, Backend backend, uint cookie);
};

namespace {

QDBusMessage makeCall(ScreensaverInhibitorImpl::Backend backend, const char *method) {
    if (backend == ScreensaverInhibitorImpl::Backend::FreeDesktop) {
        return QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.ScreenSaver"),
                                              QStringLiteral("/org/freedesktop/ScreenSaver"),
                                              QStringLiteral("org.freedesktop.ScreenSaver"),
                                              QLatin1String(method));
    }
    return QDBusMessage::createMethodCall(
        QStringLiteral("org.gnome.SessionManager"), QStringLiteral("/org/gnome/SessionManager"),
        QStringLiteral("org.gnome.SessionManager"), QLatin1String(method));
}

const char *backendName(ScreensaverInhibitorImpl::Backend backend) {
    return backend == ScreensaverInhibitorImpl::Backend::FreeDesktop ? "org.freedesktop.ScreenSaver"
                                                                     : "org.gnome.SessionManager";
}

} // namespace

void ScreensaverInhibitorImpl::requestInhibit(ScreensaverInhibitor *owner) {
    if (inhibitInFlight)
        return;
    inhibitInFlight = true;
    sendInhibit(owner, Backend::FreeDesktop);
}

void ScreensaverInhibitorImpl::sendInhibit(ScreensaverInhibitor *owner, Backend backend) {
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        // 无会话总线时 asyncCall 返回空对象、watcher 不发 finished，直接按调用失败走完回退链
        handleInhibitReply(
            owner, backend,
            QDBusMessage::createError(QStringLiteral("org.freedesktop.DBus.Error.Disconnected"),
                                      QStringLiteral("session bus unavailable")));
        return;
    }
    QDBusMessage message = makeCall(backend, "Inhibit");
    if (backend == Backend::FreeDesktop)
        message << appName() << inhibitReason();
    else
        message << appName() << uint(0) << inhibitReason() << kInhibitGnomeIdle;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(message), owner);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, owner,
                     [this, owner, backend](QDBusPendingCallWatcher *call) {
                         call->deleteLater();
                         handleInhibitReply(owner, backend, call->reply());
                     });
}

void ScreensaverInhibitorImpl::handleInhibitReply(ScreensaverInhibitor *owner, Backend backend,
                                                  const QDBusMessage &reply) {
    if (reply.type() != QDBusMessage::ReplyMessage) {
        const QString error = reply.errorMessage().isEmpty() ? QStringLiteral("D-Bus call failed")
                                                             : reply.errorMessage();
        if (backend == Backend::FreeDesktop && inhibited) {
            // 服务不存在、未提供接口或调用失败 / 超时都走 GNOME 会话抑制回退
            OXBOW_LOG_DEBUG() << "org.freedesktop.ScreenSaver Inhibit failed:" << error
                              << "; falling back to org.gnome.SessionManager";
            sendInhibit(owner, Backend::Gnome);
            return;
        }
        inhibitInFlight = false;
        if (inhibited)
            OXBOW_LOG_WARNING() << "screensaver inhibition unavailable:" << backendName(backend)
                                << error;
        return;
    }

    inhibitInFlight = false;
    const uint cookie = reply.arguments().isEmpty() ? 0u : reply.arguments().at(0).toUInt();
    if (!inhibited) {
        // 在飞期间目标已转为不抑制：cookie 回来立即补释放
        sendUninhibit(owner, backend, cookie);
        return;
    }
    activeBackend = backend;
    activeCookie = cookie;
}

void ScreensaverInhibitorImpl::sendUninhibit(ScreensaverInhibitor *owner, Backend backend,
                                             uint cookie) {
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return; // 总线断开时抑制随连接消失由服务端回收
    const char *method = backend == Backend::FreeDesktop ? "UnInhibit" : "Uninhibit";
    QDBusMessage message = makeCall(backend, method);
    message << cookie;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(message), owner);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, owner,
                     [backend](QDBusPendingCallWatcher *call) {
                         call->deleteLater();
                         const QDBusMessage reply = call->reply();
                         if (reply.type() != QDBusMessage::ReplyMessage)
                             OXBOW_LOG_WARNING()
                                 << "screensaver release failed:" << backendName(backend)
                                 << reply.errorMessage();
                     });
}

ScreensaverInhibitor::ScreensaverInhibitor(QWidget *hostWindow)
    : QObject(hostWindow), m_impl(std::make_unique<ScreensaverInhibitorImpl>()) {}

ScreensaverInhibitor::~ScreensaverInhibitor() { setInhibited(false); }

void ScreensaverInhibitor::setInhibited(bool inhibited) {
    if (m_impl->inhibited == inhibited)
        return;
    m_impl->inhibited = inhibited;
    if (inhibited) {
        m_impl->requestInhibit(this);
        return;
    }
    if (m_impl->activeBackend != ScreensaverInhibitorImpl::Backend::None) {
        const auto backend = m_impl->activeBackend;
        const uint cookie = m_impl->activeCookie;
        m_impl->activeBackend = ScreensaverInhibitorImpl::Backend::None;
        m_impl->activeCookie = 0;
        m_impl->sendUninhibit(this, backend, cookie);
    }
}
