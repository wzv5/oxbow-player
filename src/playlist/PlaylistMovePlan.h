#pragma once

#include "pch.h"

// 输入目标顺序（旧实体序下标的排列），返回手册口径的 playlist-move 命令批 (from, to)：
// index2 指向目标条目，只用 [0, n - 1] 内的现有下标，不越界追加到末尾。
inline QList<QPair<int, int>> buildPlaylistMovePlan(const QList<int> &target) {
    const int n = int(target.size());
    if (n <= 1)
        return {};

    // LIS 作锚点，链尾在 lenEnd 等于 L 时优先取目标末项：否则 L = 1 的逆序排列
    // 会走末位特殊处理，突破 n - 1 条上界。
    QList<int> tailsVal;
    QList<int> tailsIdx;
    QList<int> parent(n, -1);
    QList<int> lenEnd(n, 0);
    for (int i = 0; i < n; ++i) {
        const int x = target.at(i);
        const int pos =
            int(std::lower_bound(tailsVal.begin(), tailsVal.end(), x) - tailsVal.begin());
        lenEnd[i] = pos + 1;
        if (pos > 0)
            parent[i] = tailsIdx.at(pos - 1);
        if (pos == int(tailsVal.size())) {
            tailsVal.append(x);
            tailsIdx.append(i);
        } else {
            tailsVal[pos] = x;
            tailsIdx[pos] = i;
        }
    }
    const int L = int(tailsVal.size());
    int chainEnd = n - 1;
    if (lenEnd.at(n - 1) != L) {
        for (int i = 0; i < n; ++i) {
            if (lenEnd.at(i) == L) {
                chainEnd = i;
                break;
            }
        }
    }
    QList<char> isAnchor(n, 0);
    for (int cur = chainEnd; cur >= 0; cur = parent.at(cur))
        isAnchor[cur] = 1;

    // 从目标末尾向前构造：锚点与目标的相对次序本就一致，跳过即可。
    QList<int> cur(n);
    for (int i = 0; i < n; ++i)
        cur[i] = i;
    QList<QPair<int, int>> plan;
    const auto applyMove = [&](int from, int to) {
        const int v = cur.at(from);
        cur.removeAt(from);
        cur.insert(from < to ? to - 1 : to, v);
        plan.append({from, to});
    };
    for (int p = n - 1; p >= 0; --p) {
        if (isAnchor.at(p))
            continue;
        const int x = target.at(p);
        if (p < n - 1) {
            const int i = cur.indexOf(x);
            const int j = cur.indexOf(target.at(p + 1));
            if (j == i + 1)
                continue; // 已紧邻后继
            applyMove(i, j);
        } else {
            // 不能用越界 index2 追加到末尾：先把 x 移到当前末项之前，
            // 再把当前末项移到 x 之前。
            if (cur.last() == x)
                continue;
            const int i = cur.indexOf(x);
            if (i == n - 2) {
                applyMove(n - 1, n - 2);
            } else {
                applyMove(i, n - 1);
                applyMove(n - 1, n - 2);
            }
        }
    }

    if (cur != target) {
        // 不变量破坏时不下发错误命令表；正常排列不进入此路。
        Q_ASSERT(false);
        return {};
    }
    return plan;
}
