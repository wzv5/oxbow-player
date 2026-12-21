#include "pch.h"

#include "AppearanceManager.h"

#include "Logging.h"

namespace {

// N227：样式提示归一化层。macOS 原生样式默认把表单标签右对齐、整块居中、
// 域按 sizeHint 定宽，与其余平台不一致；同类样式差异在此加规则，不逐表单写策略。
class NormalizedStyleProxy : public QProxyStyle {
  public:
    using QProxyStyle::QProxyStyle;

    int styleHint(StyleHint hint, const QStyleOption *option = nullptr,
                  const QWidget *widget = nullptr,
                  QStyleHintReturn *returnData = nullptr) const override {
        switch (hint) {
        case SH_Slider_AbsoluteSetButtons:
            return int(Qt::LeftButton | Qt::MiddleButton);
        case SH_Slider_PageSetButtons:
            return int(Qt::NoButton);
        case SH_FormLayoutLabelAlignment:
            return int(Qt::AlignLeft);
        case SH_FormLayoutFormAlignment:
            return int(Qt::AlignLeft | Qt::AlignTop);
        case SH_FormLayoutFieldGrowthPolicy:
            return int(QFormLayout::AllNonFixedFieldsGrow);
        default:
            return QProxyStyle::styleHint(hint, option, widget, returnData);
        }
    }
};

} // namespace

QStringList AppearanceManager::availableStyles() { return QStyleFactory::keys(); }

QString AppearanceManager::resolveStyle(const QString &raw, const QStringList &available,
                                        const QString &fallbackName) {
    const QString value = raw.trimmed();
    if (value.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0)
        return fallbackName;
    return available.contains(value) ? value : fallbackName;
}

Qt::ColorScheme AppearanceManager::resolveColorScheme(const QString &raw) {
    const QString value = raw.trimmed();
    if (value == QLatin1String("system"))
        return Qt::ColorScheme::Unknown;
    if (value == QLatin1String("light"))
        return Qt::ColorScheme::Light;
    if (value == QLatin1String("dark"))
        return Qt::ColorScheme::Dark;
    return Qt::ColorScheme::Unknown;
}

AppearanceManager::AppearanceManager()
    : m_platformDefaultStyle(QApplication::style()->objectName()) {}

void AppearanceManager::apply(const QString &styleRaw, const QString &colorSchemeRaw) {
    const QString target = resolveStyle(styleRaw, availableStyles(), m_platformDefaultStyle);
    QStyle *current = QApplication::style();
    if (target != current->objectName() || current != m_styleProxy) {
        if (QStyle *base = QStyleFactory::create(target)) {
            auto *proxy = new NormalizedStyleProxy(base);
            proxy->setObjectName(base->objectName());
            QApplication::setStyle(proxy);
            m_styleProxy = proxy;
        } else {
            OXBOW_LOG_WARNING().noquote()
                << QStringLiteral("AppearanceManager: QStyleFactory::create(%1) failed, keeping "
                                  "current style")
                       .arg(target);
        }
    }
    QGuiApplication::styleHints()->setColorScheme(resolveColorScheme(colorSchemeRaw));
}
