#include "pch.h"

#include "singleinstance/MultiOpenMode.h"

namespace MultiOpen {

Mode platformDefault() {
#ifdef Q_OS_MACOS
    return Mode::ReplaceAndPlay;
#else
    return Mode::NewWindow;
#endif
}

Mode parse(const QString &iniValue) {
    const QString value = iniValue.trimmed();
    if (value == QLatin1String("replaceAndPlay"))
        return Mode::ReplaceAndPlay;
    if (value == QLatin1String("appendToDefault"))
        return Mode::AppendToDefault;
    // newWindow 与缺键、无法识别的值同一出口：平台默认（macOS 无「打开新窗口」档）
    return platformDefault();
}

QString iniName(Mode mode) {
    switch (mode) {
    case Mode::NewWindow:
        return QStringLiteral("newWindow");
    case Mode::ReplaceAndPlay:
        return QStringLiteral("replaceAndPlay");
    case Mode::AppendToDefault:
        return QStringLiteral("appendToDefault");
    }
    return QString();
}

} // namespace MultiOpen
