// N176：勾选态图标前景挑选判据测试。

#include "pch.h"

#include <QtTest/QtTest>

#include "ui/AppearanceManager.h"

class TestAppearanceIconTint : public QObject {
    Q_OBJECT

  private slots:
    void picksHigherContrastCandidate();
    void fallsBackWhenUnmeasurable();
};

namespace {

QPalette paletteWith(const QColor &highlightedText, const QColor &windowText) {
    QPalette pal;
    pal.setColor(QPalette::HighlightedText, highlightedText);
    pal.setColor(QPalette::WindowText, windowText);
    return pal;
}

} // namespace

void TestAppearanceIconTint::picksHigherContrastCandidate() {
    // 浅底取 WindowText（fusion 浅色缺陷的修法），深底保留 HighlightedText
    const QPalette pal = paletteWith(Qt::white, Qt::black);
    QCOMPARE(AppearanceManager::pickIconTint(QColor(0x30, 0x30, 0x30), pal),
             pal.color(QPalette::HighlightedText));
    QCOMPARE(AppearanceManager::pickIconTint(QColor(0xE0, 0xE0, 0xE0), pal),
             pal.color(QPalette::WindowText));
    // 两候选对比度相等取 HighlightedText：#888888 对 #F0F0F0 与 #202020 的 qGray 差同为 104
    const QPalette mid = paletteWith(QColor(0xF0, 0xF0, 0xF0), QColor(0x20, 0x20, 0x20));
    QCOMPARE(AppearanceManager::pickIconTint(QColor(0x88, 0x88, 0x88), mid),
             mid.color(QPalette::HighlightedText));
}

void TestAppearanceIconTint::fallsBackWhenUnmeasurable() {
    // 测不出（无效底）即退化为 WindowText：不换色，不赌一个可能贴底的白
    const QPalette pal = paletteWith(Qt::white, Qt::black);
    QCOMPARE(AppearanceManager::pickIconTint(QColor(), pal), pal.color(QPalette::WindowText));
}

QTEST_GUILESS_MAIN(TestAppearanceIconTint)

#include "tst_AppearanceIconTint.moc"
