// 窗口态对象的形态规则单测（纯类型，无窗口）。
// ctest --test-dir build -C Debug -R WindowPlacementState 跑本套件；
// oxbow_tests_WindowPlacementState <槽名> 跑单用例（直跑带 QT_ASSUME_STDERR_HAS_CONSOLE=1
// 与 QT_FORCE_STDERR_LOGGING=1，见 AGENTS《六、测试》）

#include "pch.h"

#include <QtTest/QtTest>

#include "ui/WindowPlacementState.h"

namespace {

BaseSnapshot makeSnapshot(WindowPlacement base, int x) {
    BaseSnapshot snap;
    snap.base = base;
    snap.baseRect = QRect(x, x, 482, 456);
    snap.leftPaneWidth = x;
    snap.zoom = 0.25 * x;
    snap.panX = 0.5 * x;
    snap.panY = -0.5 * x;
    return snap;
}

} // namespace

class TestWindowPlacementState : public QObject {
    Q_OBJECT

  private slots:
    // 4 个 Enter：Normal / Maximized 来源 × Fullscreen / Mini 目标
    void enterFullscreenFromNormal();
    void enterFullscreenFromMaximized();
    void enterMiniFromNormal();
    void enterMiniFromMaximized();
    // 2 个 Leave：从 Fullscreen / Mini 各退一次，退路恒 base
    void leaveFullscreenToBase();
    void leaveMiniToBase();
    // 2 个 Switch：FS→Mini、Mini→FS
    void switchFullscreenToMini();
    void switchMiniToFullscreen();
    // 快照只取一次：Enter 后再次供给被忽略（离开未落定重进复用旧快照）
    void snapshotTakenOnceAndReusedOnReenter();
    // 互切不重取：Switch 不改快照、退路仍是最初的 base
    void switchKeepsSnapshot();
    // completeLeave 才清快照；Leave 后快照保留
    void leaveKeepsSnapshotUntilComplete();
    // 非法目标：Normal / Maximized 不被接受、状态不动
    void rejectsNormalAndMaximizedTargets();
    // 普通域现值：只认 Normal / Maximized，替代形态期间一律拒绝
    void nonAlternateUpdatesOnlyInNormalDomain();

  private:
    WindowPlacementState m_state;
};

void TestWindowPlacementState::enterFullscreenFromNormal() {
    m_state = {};
    QVERIFY(m_state.planAlternate(WindowPlacement::Fullscreen) == AlternateTransition::Enter);
    QCOMPARE(m_state.current(), WindowPlacement::Fullscreen);
    QVERIFY(!m_state.snapshot().has_value()); // 供给前为空
    const BaseSnapshot snap = makeSnapshot(WindowPlacement::Normal, 10);
    m_state.acceptEnterSnapshot(snap);
    QVERIFY(m_state.snapshot().has_value());
    QCOMPARE(m_state.snapshot()->base, WindowPlacement::Normal);
    QCOMPARE(m_state.snapshot()->baseRect, QRect(10, 10, 482, 456));
}

void TestWindowPlacementState::enterFullscreenFromMaximized() {
    m_state = {};
    QVERIFY(m_state.planAlternate(WindowPlacement::Fullscreen) == AlternateTransition::Enter);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Maximized, 20));
    QCOMPARE(m_state.current(), WindowPlacement::Fullscreen);
    QCOMPARE(m_state.snapshot()->base, WindowPlacement::Maximized);
}

void TestWindowPlacementState::enterMiniFromNormal() {
    m_state = {};
    QVERIFY(m_state.planAlternate(WindowPlacement::Mini) == AlternateTransition::Enter);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 30));
    QCOMPARE(m_state.current(), WindowPlacement::Mini);
    QCOMPARE(m_state.snapshot()->base, WindowPlacement::Normal);
}

void TestWindowPlacementState::enterMiniFromMaximized() {
    m_state = {};
    QVERIFY(m_state.planAlternate(WindowPlacement::Mini) == AlternateTransition::Enter);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Maximized, 40));
    QCOMPARE(m_state.current(), WindowPlacement::Mini);
    QCOMPARE(m_state.snapshot()->base, WindowPlacement::Maximized);
}

void TestWindowPlacementState::leaveFullscreenToBase() {
    m_state = {};
    m_state.planAlternate(WindowPlacement::Fullscreen);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Maximized, 11));
    QVERIFY(m_state.planAlternate(WindowPlacement::Fullscreen) == AlternateTransition::Leave);
    QCOMPARE(m_state.current(), WindowPlacement::Maximized); // 退路恒 base
}

void TestWindowPlacementState::leaveMiniToBase() {
    m_state = {};
    m_state.planAlternate(WindowPlacement::Mini);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 12));
    QVERIFY(m_state.planAlternate(WindowPlacement::Mini) == AlternateTransition::Leave);
    QCOMPARE(m_state.current(), WindowPlacement::Normal);
}

void TestWindowPlacementState::switchFullscreenToMini() {
    m_state = {};
    m_state.planAlternate(WindowPlacement::Fullscreen);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 13));
    QVERIFY(m_state.planAlternate(WindowPlacement::Mini) == AlternateTransition::Switch);
    QCOMPARE(m_state.current(), WindowPlacement::Mini);
    // Switch 不改快照：base 与退路都不随互切漂移
    QCOMPARE(m_state.snapshot()->baseRect, QRect(13, 13, 482, 456));
    QCOMPARE(m_state.snapshot()->base, WindowPlacement::Normal);
}

void TestWindowPlacementState::switchMiniToFullscreen() {
    m_state = {};
    m_state.planAlternate(WindowPlacement::Mini);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Maximized, 14));
    QVERIFY(m_state.planAlternate(WindowPlacement::Fullscreen) == AlternateTransition::Switch);
    QCOMPARE(m_state.current(), WindowPlacement::Fullscreen);
    QCOMPARE(m_state.snapshot()->base, WindowPlacement::Maximized);
}

void TestWindowPlacementState::snapshotTakenOnceAndReusedOnReenter() {
    m_state = {};
    m_state.planAlternate(WindowPlacement::Fullscreen);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 15));
    // 离开（计划未完成，快照保留）→ 重进：不得按当前几何重采，复用旧快照
    QVERIFY(m_state.planAlternate(WindowPlacement::Fullscreen) == AlternateTransition::Leave);
    QCOMPARE(m_state.current(), WindowPlacement::Normal);
    QVERIFY(m_state.snapshot().has_value()); // Leave 后保留
    QVERIFY(m_state.planAlternate(WindowPlacement::Mini) == AlternateTransition::Enter);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 99)); // 伪采集被拒
    QCOMPARE(m_state.snapshot()->baseRect, QRect(15, 15, 482, 456));        // 复用旧值
    QCOMPARE(m_state.snapshot()->zoom, 0.25 * 15);
}

void TestWindowPlacementState::switchKeepsSnapshot() {
    m_state = {};
    m_state.planAlternate(WindowPlacement::Mini);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 16));
    m_state.planAlternate(WindowPlacement::Fullscreen);                     // Switch
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 98)); // 互切不重取
    m_state.planAlternate(WindowPlacement::Mini);                           // Switch 回来
    QCOMPARE(m_state.snapshot()->baseRect, QRect(16, 16, 482, 456));
    QCOMPARE(m_state.snapshot()->base, WindowPlacement::Normal);
    QCOMPARE(m_state.current(), WindowPlacement::Mini);
    // 互切后离开：退路仍是最初的 base
    m_state.planAlternate(WindowPlacement::Mini);
    QCOMPARE(m_state.current(), WindowPlacement::Normal);
}

void TestWindowPlacementState::leaveKeepsSnapshotUntilComplete() {
    m_state = {};
    m_state.planAlternate(WindowPlacement::Mini);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 17));
    m_state.planAlternate(WindowPlacement::Mini); // Leave
    QVERIFY(m_state.snapshot().has_value());
    m_state.completeLeave();
    QVERIFY(!m_state.snapshot().has_value());
    // 清空后的下一次 Enter 接受新采集
    m_state.planAlternate(WindowPlacement::Fullscreen);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 18));
    QCOMPARE(m_state.snapshot()->baseRect, QRect(18, 18, 482, 456));
}

void TestWindowPlacementState::rejectsNormalAndMaximizedTargets() {
    m_state = {};
    QVERIFY(!m_state.planAlternate(WindowPlacement::Normal).has_value());
    QVERIFY(!m_state.planAlternate(WindowPlacement::Maximized).has_value());
    QCOMPARE(m_state.current(), WindowPlacement::Normal); // 状态不动
    // 处于替代形态时同样拒绝，且不影响既有状态
    m_state.planAlternate(WindowPlacement::Fullscreen);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Normal, 19));
    QVERIFY(!m_state.planAlternate(WindowPlacement::Normal).has_value());
    QVERIFY(!m_state.planAlternate(WindowPlacement::Maximized).has_value());
    QCOMPARE(m_state.current(), WindowPlacement::Fullscreen);
}

void TestWindowPlacementState::nonAlternateUpdatesOnlyInNormalDomain() {
    m_state = {};
    // 普通域内的最大化 ↔ 还原：不涉及快照
    QVERIFY(m_state.setCurrentNonAlternate(WindowPlacement::Maximized));
    QCOMPARE(m_state.current(), WindowPlacement::Maximized);
    QVERIFY(m_state.setCurrentNonAlternate(WindowPlacement::Normal));
    // 替代目标一律拒绝（那走 planAlternate），状态不动
    QVERIFY(!m_state.setCurrentNonAlternate(WindowPlacement::Fullscreen));
    QVERIFY(!m_state.setCurrentNonAlternate(WindowPlacement::Mini));
    QCOMPARE(m_state.current(), WindowPlacement::Normal);
    // 处于替代形态期间同样拒绝，且不清快照
    m_state.planAlternate(WindowPlacement::Mini);
    m_state.acceptEnterSnapshot(makeSnapshot(WindowPlacement::Maximized, 21));
    QVERIFY(!m_state.setCurrentNonAlternate(WindowPlacement::Normal));
    QCOMPARE(m_state.current(), WindowPlacement::Mini);
    QVERIFY(m_state.snapshot().has_value());
}

QTEST_GUILESS_MAIN(TestWindowPlacementState)

#include "tst_WindowPlacementState.moc"
