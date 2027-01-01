#include "pch.h"

#include <QtTest/QtTest>

#include "platform/ScreensaverInhibitor.h"

// N245：屏保抑制判据真值表与 mpv update_screensaver_state 等价性。

namespace {

// mpv 的 saver_state 口径（no=0 / yes=1 / always=2），抑制为其反相
bool mpvReferenceInhibit(int stopScreensaver, bool playbackActive) {
    const bool saverState = (!playbackActive || !stopScreensaver) && stopScreensaver != 2;
    return !saverState;
}

} // namespace

class TestScreensaverInhibitor : public QObject {
    Q_OBJECT

  private slots:
    void truthTable();
    void matchesMpvSaverState();
    void unknownFallsBackToYes();
};

void TestScreensaverInhibitor::truthTable() {
    using Screensaver::shouldInhibit;
    QCOMPARE(shouldInhibit(QStringLiteral("always"), false), true);
    QCOMPARE(shouldInhibit(QStringLiteral("always"), true), true);
    QCOMPARE(shouldInhibit(QStringLiteral("no"), false), false);
    QCOMPARE(shouldInhibit(QStringLiteral("no"), true), false);
    QCOMPARE(shouldInhibit(QStringLiteral("yes"), false), true);
    QCOMPARE(shouldInhibit(QStringLiteral("yes"), true), false);
}

void TestScreensaverInhibitor::matchesMpvSaverState() {
    using Screensaver::shouldInhibit;
    const struct {
        const char *mode;
        int value;
    } modes[] = {{"no", 0}, {"yes", 1}, {"always", 2}};
    for (const auto &mode : modes) {
        for (const bool playing : {false, true}) {
            const bool coreIdle = !playing;
            QCOMPARE(shouldInhibit(QString::fromLatin1(mode.mode), coreIdle),
                     mpvReferenceInhibit(mode.value, playing));
        }
    }
}

void TestScreensaverInhibitor::unknownFallsBackToYes() {
    using Screensaver::shouldInhibit;
    for (const auto &mode : {QString(), QStringLiteral("maybe"), QStringLiteral("YES")}) {
        QCOMPARE(shouldInhibit(mode, false), true);
        QCOMPARE(shouldInhibit(mode, true), false);
    }
}

QTEST_GUILESS_MAIN(TestScreensaverInhibitor)

#include "tst_ScreensaverInhibitor.moc"
