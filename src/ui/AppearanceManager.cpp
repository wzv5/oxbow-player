#include "pch.h"

#include "AppearanceManager.h"

#include "ControlBarButton.h"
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

// N176：勾选态前景取色器。宿主用静置的真实 ControlBarButton，测量与真实按钮共用
// paintEvent（含 macOS 自绘分支）；调色板随应用事件自动重解析，故缓存键直接存
// 样式名与宿主调色板（皆 COW，稳态零分配），不另接外观事件。
class CheckedTintProbe {
  public:
    // 尺寸与控制栏可勾选按钮同构（36×36、图标位 24）；不设常量，改它必须连真实按钮一起改
    CheckedTintProbe() {
        m_probe.setCheckable(true);
        m_probe.setChecked(true);
        m_probe.setFixedSize(36, 36);
        m_probe.setIconSize(QSize(24, 24));
    }

    QColor tint() {
        const QString styleName = QApplication::style()->objectName();
        const QPalette pal = m_probe.palette();
        if (m_style == styleName && m_palette == pal && m_value.isValid())
            return m_value;
        m_style = styleName;
        m_palette = pal;
        m_value = AppearanceManager::pickIconTint(measure(), pal);
        return m_value;
    }

  private:
    // 先垫 Window 底再 render：WinUI 那族填充自带 alpha，垫底才得到屏幕上的合成色；
    // 只取中心 1/2 内 alpha≥200 的像素，避开描边与圆角的抗锯齿混色。
    QColor measure() {
        QPixmap pixmap(36, 36);
        pixmap.fill(m_probe.palette().color(QPalette::Window));
        {
            QPainter painter(&pixmap);
            m_probe.render(&painter);
        }
        const QImage image = pixmap.toImage();
        const int low = 36 / 4;
        const int high = 36 - low;
        long long sumRed = 0, sumGreen = 0, sumBlue = 0;
        int solid = 0, total = 0;
        for (int y = low; y < high; ++y) {
            for (int x = low; x < high; ++x) {
                const QRgb rgb = image.pixel(x, y);
                ++total;
                if (qAlpha(rgb) < 200)
                    continue;
                sumRed += qRed(rgb);
                sumGreen += qGreen(rgb);
                sumBlue += qBlue(rgb);
                ++solid;
            }
        }
        if (solid * 2 <= total)
            return QColor();
        return QColor(qRound(sumRed / double(solid)), qRound(sumGreen / double(solid)),
                      qRound(sumBlue / double(solid)));
    }

    ControlBarButton m_probe;
    QString m_style;
    QPalette m_palette;
    QColor m_value;
};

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
    : m_platformDefaultStyle(QApplication::style()->objectName()),
      m_checkedTint(std::make_unique<CheckedTintProbe>()) {}

AppearanceManager::~AppearanceManager() = default;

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

QColor AppearanceManager::pickIconTint(const QColor &bg, const QPalette &pal) {
    const QColor highlighted = pal.color(QPalette::HighlightedText);
    const QColor windowText = pal.color(QPalette::WindowText);
    if (!bg.isValid())
        return windowText;
    const int bgGray = qGray(bg.rgb());
    const int onDiff = qAbs(bgGray - qGray(highlighted.rgb()));
    const int offDiff = qAbs(bgGray - qGray(windowText.rgb()));
    return onDiff >= offDiff ? highlighted : windowText;
}

QColor AppearanceManager::checkedIconTint() { return m_checkedTint->tint(); }
