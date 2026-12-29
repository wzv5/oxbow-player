// PlaylistMovePlan 单元测试（N241）：命令表下标合法性、回放正确性、条数上界与确定性。

#include "pch.h"

#include <QtTest/QtTest>

#include "playlist/PlaylistMovePlan.h"

namespace {

// 独立求 LIS 长度（O(n^2) 动态规划），不与被测实现共享路径
int lisLength(const QList<int> &t) {
    const int n = int(t.size());
    int best = 0;
    QList<int> dp(n, 1);
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < i; ++j) {
            if (t.at(j) < t.at(i))
                dp[i] = qMax(dp.at(i), dp.at(j) + 1);
        }
        best = qMax(best, dp.at(i));
    }
    return best;
}

// 按手册语义回放命令表
QList<int> applyPlan(int n, const QList<QPair<int, int>> &plan) {
    QList<int> cur(n);
    for (int i = 0; i < n; ++i)
        cur[i] = i;
    for (const auto &[from, to] : plan) {
        const int v = cur.at(from);
        cur.removeAt(from);
        cur.insert(from < to ? to - 1 : to, v);
    }
    return cur;
}

// 校验下标合法、回放等于目标、条数不破双上界、重复调用结果一致
void verifyPlan(const QList<int> &target) {
    const int n = int(target.size());
    const QList<QPair<int, int>> plan = buildPlaylistMovePlan(target);
    QCOMPARE(buildPlaylistMovePlan(target), plan);
    for (const auto &[from, to] : plan) {
        QVERIFY(from >= 0 && from < n);
        QVERIFY(to >= 0 && to < n);
        QVERIFY(from != to);
    }
    QCOMPARE(applyPlan(n, plan), target);
    const int L = lisLength(target);
    QVERIFY(plan.size() <= n - L + 1);
    QVERIFY(n == 0 || plan.size() <= n - 1);
}

} // namespace

class TestPlaylistMovePlan : public QObject {
    Q_OBJECT

  private slots:
    void emptyAndSingle();
    void singleItemMoves();
    void multiSelectRigidShift();
    void tailPlacementUsesDocumentedCommands();
    void allPermutations();
};

void TestPlaylistMovePlan::emptyAndSingle() {
    QVERIFY(buildPlaylistMovePlan({}).isEmpty());
    QVERIFY(buildPlaylistMovePlan({0}).isEmpty());
    QVERIFY(buildPlaylistMovePlan({0, 1, 2, 3}).isEmpty());
}

void TestPlaylistMovePlan::singleItemMoves() {
    verifyPlan({1, 0, 2, 3}); // 上移
    QCOMPARE(buildPlaylistMovePlan({1, 0, 2, 3}).size(), 1);
    verifyPlan({0, 2, 1, 3}); // 下移
    QCOMPARE(buildPlaylistMovePlan({0, 2, 1, 3}).size(), 1);
    verifyPlan({2, 0, 1, 3}); // 到顶
    QCOMPARE(buildPlaylistMovePlan({2, 0, 1, 3}).size(), 1);
    verifyPlan({1, 2, 3, 0}); // 到底：不能用越界 index2 追加，需 2 条合法命令
    QCOMPARE(buildPlaylistMovePlan({1, 2, 3, 0}).size(), 2);
}

void TestPlaylistMovePlan::multiSelectRigidShift() {
    // 多选刚性平移各示例对应的目标排列（旧实体序下标）
    verifyPlan({1, 0, 3, 2, 4}); // 选中 {1,3} 上移
    verifyPlan({0, 2, 1, 4, 3}); // 选中 {1,3} 下移
    verifyPlan({1, 3, 0, 2, 4}); // 选中 {1,3} 移到顶部
    verifyPlan({0, 2, 4, 1, 3}); // 选中 {1,3} 移到底部
    verifyPlan({0, 3, 1, 2});    // 选中 {2,3} 下移
    // [A,B,C,D] 选中 B,C 上移
    const QList<QPair<int, int>> plan = buildPlaylistMovePlan({1, 2, 0, 3});
    QCOMPARE(plan.size(), 1);
    QCOMPARE(plan.at(0).first, 0);
    QCOMPARE(plan.at(0).second, 3);
    verifyPlan({1, 2, 0, 3});
}

void TestPlaylistMovePlan::tailPlacementUsesDocumentedCommands() {
    // 目标末项落位：下标都须在 [0, n) 内，不经 index2 == n
    verifyPlan({1, 2, 3, 0});
    verifyPlan({2, 3, 4, 0, 1});
    verifyPlan({2, 1, 0});
}

void TestPlaylistMovePlan::allPermutations() {
    for (int n = 1; n <= 7; ++n) {
        QList<int> perm(n);
        for (int i = 0; i < n; ++i)
            perm[i] = i;
        do {
            verifyPlan(perm);
        } while (std::next_permutation(perm.begin(), perm.end()));
    }
}

QTEST_GUILESS_MAIN(TestPlaylistMovePlan)

#include "tst_PlaylistMovePlan.moc"
