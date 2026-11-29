#include "pch.h"

#include "platform/PlatformPolicy.h"

namespace Platform {

bool isXcb() { return QGuiApplication::platformName() == QLatin1String("xcb"); }

bool isWaylandSession() {
    return qEnvironmentVariable("XDG_SESSION_TYPE") == QLatin1String("wayland") &&
           !qEnvironmentVariable("WAYLAND_DISPLAY").isEmpty();
}

bool isNativeWayland() { return QGuiApplication::platformName() == QLatin1String("wayland"); }

bool needsX11Egl(Backend backend) {
    return backend == Backend::Wid && isXcb() && isWaylandSession();
}

QString selectQpaPlatform(BackendChoice choice) {
#ifdef Q_OS_WIN
    Q_UNUSED(choice);
    return QString();
#else
    if (qApp)
        return QString();
    const QString explicitPlatform = qEnvironmentVariable("QT_QPA_PLATFORM");
    if (isWaylandSession()) {
        if (choice != BackendChoice::OpenGL) {
            qputenv("QT_QPA_PLATFORM", "xcb");
            return explicitPlatform.isEmpty()
                       ? QStringLiteral("QPA=xcb (wayland session, wid preferred)")
                       : QStringLiteral("QPA=xcb, overrides user value '%1' (wayland session, "
                                        "wid preferred)")
                             .arg(explicitPlatform);
        }
        if (explicitPlatform.isEmpty()) {
            qputenv("QT_QPA_PLATFORM", "wayland");
            return QStringLiteral("QPA=wayland (wayland session + opengl)");
        }
        return QString();
    }
    if (explicitPlatform.isEmpty()) {
        qputenv("QT_QPA_PLATFORM", "xcb");
        return QStringLiteral("QPA=xcb (default)");
    }
    return QString();
#endif
}

std::optional<Backend> resolveBackend(BackendChoice choice) {
    // 原生 Wayland 无可嵌 XID，wid 偏好落 OpenGL；未编入 OpenGL 则无可用后端
    if (isNativeWayland() && choice != BackendChoice::OpenGL)
        return kOpenGLCompiled ? std::optional<Backend>(Backend::OpenGL) : std::nullopt;
    if (choice == BackendChoice::Wid)
        return Backend::Wid;
    if (choice == BackendChoice::OpenGL)
        return Backend::OpenGL;
    return Backend::Wid; // auto
}

} // namespace Platform
