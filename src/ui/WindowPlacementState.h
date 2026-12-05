#pragma once

#include "pch.h"

#include "WindowStateHost.h"

// 进入替代形态时采集的一份事实（唯一 base 快照，主窗持有）。
// base 是退出目的地；baseRect 最大化来源取平台还原位、普通来源取 geometry()。
// 退出与未落定重进都复用本快照，不重采、不查被污染的 normalGeometry()。
struct BaseSnapshot {
    WindowPlacement base = WindowPlacement::Normal;
    QRect baseRect;
    int leftPaneWidth = 0;
    int playlistWidth = 0;
    double zoom = 0.0;
    double panX = 0.0;
    double panY = 0.0;
};

enum class AlternateTransition { Enter, Leave, Switch };

// 产品已承诺的当前形态与唯一 base 快照。current 在请求发出时即更新，平台几何的
// 异步落定由主窗的在途计划表达。
class WindowPlacementState {
  public:
    // 计算并应用一次形态转移；target 只接受 Fullscreen / Mini，其余返回空、状态不动。
    //   同值 → Leave：current 置为快照 base，快照保留到 completeLeave。
    //   非替代形态 → Enter：current 置为 target，快照由 acceptEnterSnapshot 供给。
    //   替代形态且异值 → Switch：current 置为 target，快照不动。
    std::optional<AlternateTransition> planAlternate(WindowPlacement target);

    // Enter 的快照供给；已有快照（上一离开计划未完成）时忽略，不重采未落定几何。
    void acceptEnterSnapshot(BaseSnapshot snapshot);

    // 离开计划完成时清空快照
    void completeLeave();

    // 普通 / 最大化域的现值更新；处于替代形态时拒绝（替代域只经 planAlternate）
    bool setCurrentNonAlternate(WindowPlacement target);

    WindowPlacement current() const { return m_current; }
    const std::optional<BaseSnapshot> &snapshot() const { return m_snapshot; }

  private:
    WindowPlacement m_current = WindowPlacement::Normal;
    std::optional<BaseSnapshot> m_snapshot;
};

inline std::optional<AlternateTransition>
WindowPlacementState::planAlternate(WindowPlacement target) {
    if (!isAlternatePlacement(target))
        return std::nullopt;
    if (m_current == target) {
        // Leave：退路恒 base；快照缺失（正常时序不会发生）时退 Normal
        m_current = m_snapshot ? m_snapshot->base : WindowPlacement::Normal;
        return AlternateTransition::Leave;
    }
    if (isAlternatePlacement(m_current)) {
        // Switch：只改形态，快照与退路都不动
        m_current = target;
        return AlternateTransition::Switch;
    }
    // Enter：无快照时由 acceptEnterSnapshot 供给；已有快照复用
    m_current = target;
    return AlternateTransition::Enter;
}

inline void WindowPlacementState::acceptEnterSnapshot(BaseSnapshot snapshot) {
    if (!isAlternatePlacement(m_current) || m_snapshot)
        return;
    m_snapshot = std::move(snapshot);
}

inline void WindowPlacementState::completeLeave() { m_snapshot.reset(); }

inline bool WindowPlacementState::setCurrentNonAlternate(WindowPlacement target) {
    if (isAlternatePlacement(target) || isAlternatePlacement(m_current))
        return false; // 替代域变更只经 planAlternate
    m_current = target;
    return true;
}
