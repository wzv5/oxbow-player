// 小窗保比追踪器单测（纯类型，无窗口）。断言数值按 windowBorderWidth=1 /
// miniTitleBarHeight=24（窗框 = 2×26）与 16:9 比例手工推得，常量改动须同步重推
// （口径同 tst_FrameMetrics 头注）。
// ctest --test-dir build -C Debug -R MiniAspectTracker 跑本套件

#include "pch.h"

#include <QtTest/QtTest>

#include "Constants.h"
#include "ui/FrameMetrics.h"
#include "ui/MiniAspectTracker.h"

namespace {
// 16:9 实数比例（同 tst_FrameMetrics）
double ratio() { return 400.0 / 225.0; }
} // namespace

class TestMiniAspectTracker : public QObject {
    Q_OBJECT

  private slots:
    // 宽驱动：只有宽变即以宽为准（高按比反推）
    void widthDrivenAxis();
    // 高驱动：只有高变即以高为准（宽按比反推）
    void heightDrivenAxis();
    // 两轴同变或首帧无基准：沿用上一轴（缺省宽为准）
    void bothAxesOrNoBaseKeepsAxis();
    // 重复系统提案不误切轴
    void repeatedProposalKeepsAxis();
    // 自己的写回不污染系统基准（expectedWrite 分账）
    void writeBackDoesNotPolluteBase();
    // 布局钳过后的基准：下限钳宽只影响目标，观察基准记未经修正的提案
    void clampedWidthKeepsRawProposalBase();
    // 无事件预期收口：目标等于现尺寸、没有事件时预期被 noteWrite 清掉
    void writeWithoutEventConsumesExpectation();
    // 外部程序性定尺（无登记或与登记不符）整体作废
    void externalWriteResets();
    // reset 清全部观察
    void resetClearsEverything();

  private:
    static const int kMinWidth = 200; // 视频区宽下限（同 App::miniMinWidth()）
};

void TestMiniAspectTracker::widthDrivenAxis() {
    MiniAspectTracker tracker;
    tracker.noteSystemProposal(QSize(402, 251)); // 等比起步（基准确立）
    // 系统提案只有宽变（402→602，高不动）：宽为准 → 视频 600，高 = round(600/r) = 338
    tracker.noteSystemProposal(QSize(602, 251));
    const QSize target = tracker.targetFor(QSize(602, 251), ratio(), kMinWidth);
    QCOMPARE(target, QSize(602, 364)); // 高取反推值而非提案的 251
}

void TestMiniAspectTracker::heightDrivenAxis() {
    MiniAspectTracker tracker;
    tracker.noteSystemProposal(QSize(402, 251));
    // 只有高变（251→361，宽不动）：高为准 → 视频高 335 → 宽 = round(335*r) = 596
    tracker.noteSystemProposal(QSize(402, 361));
    const QSize target = tracker.targetFor(QSize(402, 361), ratio(), kMinWidth);
    QCOMPARE(target, FrameMetrics::miniClientSize(QSize(596, 335)));
}

void TestMiniAspectTracker::bothAxesOrNoBaseKeepsAxis() {
    MiniAspectTracker tracker;
    // 首帧无基准：缺省宽为准（提案 402×361，宽驱动 → 视频宽 400）
    QCOMPARE(tracker.targetFor(QSize(402, 361), ratio(), kMinWidth),
             FrameMetrics::miniClientSize(QSize(400, 225)));
    tracker.noteSystemProposal(QSize(402, 251));
    tracker.noteSystemProposal(QSize(402, 361)); // 高驱动确立
    tracker.noteSystemProposal(QSize(802, 551)); // 两轴同变：沿用高驱动 → 视频高 525
    // → 宽 = round(525*r) = 933 → 目标 (935, 551)
    QCOMPARE(tracker.targetFor(QSize(802, 551), ratio(), kMinWidth),
             FrameMetrics::miniClientSize(QSize(933, 525)));
}

void TestMiniAspectTracker::repeatedProposalKeepsAxis() {
    MiniAspectTracker tracker;
    tracker.noteSystemProposal(QSize(402, 251));
    tracker.noteSystemProposal(QSize(402, 361)); // 高驱动
    tracker.noteSystemProposal(QSize(402, 361)); // 重复提案：不切轴、不清基准
    QCOMPARE(tracker.targetFor(QSize(402, 361), ratio(), kMinWidth),
             FrameMetrics::miniClientSize(QSize(596, 335)));
    // 与自己写回值相同的系统提案同样不误判（写回不走 noteSystemProposal）
    tracker.expectWrite(FrameMetrics::miniClientSize(QSize(596, 335)));
    tracker.noteWrite(FrameMetrics::miniClientSize(QSize(596, 335)));
    tracker.noteSystemProposal(QSize(402, 361)); // 仍高驱动
    QCOMPARE(tracker.targetFor(QSize(402, 361), ratio(), kMinWidth),
             FrameMetrics::miniClientSize(QSize(596, 335)));
}

void TestMiniAspectTracker::writeBackDoesNotPolluteBase() {
    MiniAspectTracker tracker;
    tracker.noteSystemProposal(QSize(602, 251)); // 宽驱动基准（视频 600）
    const QSize target = tracker.targetFor(QSize(602, 251), ratio(), kMinWidth);
    tracker.expectWrite(target);
    tracker.noteWrite(target); // 自己的写回落定：基准不动
    QVERIFY(tracker.hasBase());
    // 下一帧系统提案与旧基准同宽（602，写回值 602×364 不同轴不参与）——
    // 写回没有覆盖基准，判据仍是“宽未变”→ 不切轴
    tracker.noteSystemProposal(QSize(602, 251));
    QCOMPARE(tracker.targetFor(QSize(602, 251), ratio(), kMinWidth), target);
}

void TestMiniAspectTracker::clampedWidthKeepsRawProposalBase() {
    MiniAspectTracker tracker;
    // 极窄提案：视频宽 58 < 200 → 钳到 200、按宽定高（高 = round(200/r) = 113）
    tracker.noteSystemProposal(QSize(60, 251));
    const QSize target = tracker.targetFor(QSize(60, 251), ratio(), kMinWidth);
    QCOMPARE(target, FrameMetrics::miniClientSize(QSize(200, 113)));
    // 观察基准记未经修正的提案（60），下一次同窄提案不构成轴变化
    tracker.noteSystemProposal(QSize(60, 251));
    QCOMPARE(tracker.targetFor(QSize(60, 251), ratio(), kMinWidth), target);
}

void TestMiniAspectTracker::writeWithoutEventConsumesExpectation() {
    MiniAspectTracker tracker;
    tracker.noteSystemProposal(QSize(402, 251));
    const QSize target = tracker.targetFor(QSize(402, 251), ratio(), kMinWidth);
    tracker.expectWrite(target);
    tracker.noteWrite(target); // resize() 返回后的幂等收口（无事件路径）
    // 预期已清：随后的外部程序性写不会被误认成自己的写回（会 reset 而非保基准）
    tracker.noteWrite(QSize(500, 300));
    QVERIFY(!tracker.hasBase());
}

void TestMiniAspectTracker::externalWriteResets() {
    MiniAspectTracker tracker;
    tracker.noteSystemProposal(QSize(402, 251));
    tracker.noteWrite(QSize(500, 300)); // 无登记：外部程序性定尺 → 作废
    QVERIFY(!tracker.hasBase());
    // 与登记不符同样作废
    tracker.noteSystemProposal(QSize(402, 251));
    tracker.expectWrite(QSize(602, 364));
    tracker.noteWrite(QSize(602, 400));
    QVERIFY(!tracker.hasBase());
}

void TestMiniAspectTracker::resetClearsEverything() {
    MiniAspectTracker tracker;
    tracker.noteSystemProposal(QSize(402, 251));
    tracker.expectWrite(QSize(602, 364));
    tracker.reset();
    QVERIFY(!tracker.hasBase());
    // 复位后重采：首帧无基准沿缺省宽驱动
    tracker.noteSystemProposal(QSize(402, 361));
    QCOMPARE(tracker.targetFor(QSize(402, 361), ratio(), kMinWidth),
             FrameMetrics::miniClientSize(QSize(400, 225)));
}

QTEST_GUILESS_MAIN(TestMiniAspectTracker)

#include "tst_MiniAspectTracker.moc"
