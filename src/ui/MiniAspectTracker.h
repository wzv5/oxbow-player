#pragma once

#include "pch.h"

#include "FrameMetrics.h"

// 小窗保比的观察账：系统提案与程序性写回分账。每次自发 resize 记一帧未经修正的
// 系统提案作驱动轴基准，自己的写回只用于识别、不碰基准。驱动轴规则：恰好一轴变即
// 该轴为准，两轴皆变或无基准沿用上一轴；目标在视频域派生，下限只钳宽、钳后按宽定高。
// 协议层没有 aspect hint，保比只能在 configure 回灌里自选缓冲尺寸。
class MiniAspectTracker {
  public:
    // 记一帧系统提案并按轴变化更新粘性
    void noteSystemProposal(const QSize &proposal);

    // 登记程序性写回目标（只用于识别自己的写）
    void expectWrite(const QSize &target) {
        m_expectedWrite = target;
        m_expectedValid = true;
    }

    // 写回收口：与登记相符即清预期、基准不动；否则视为外部定尺，整体作废
    void noteWrite(const QSize &actual);

    // 提案 → 保比目标（客户区尺寸）
    QSize targetFor(const QSize &proposal, double ratio, int minVideoWidth) const;

    // 进入小窗、离开小窗与外部定尺时作废全部观察
    void reset();

    bool hasBase() const { return m_hasBase; }

  private:
    QSize m_lastSystemProposal; // 未经修正的系统提案（驱动轴基准）
    bool m_hasBase = false;
    QSize m_expectedWrite; // 登记的程序性写回目标（只识别，不作基准）
    bool m_expectedValid = false;
    bool m_widthDriven = true; // 驱动轴粘性（缺省宽为准）
};

inline void MiniAspectTracker::noteSystemProposal(const QSize &proposal) {
    if (m_hasBase) {
        const bool widthChanged = proposal.width() != m_lastSystemProposal.width();
        const bool heightChanged = proposal.height() != m_lastSystemProposal.height();
        if (widthChanged != heightChanged)
            m_widthDriven = widthChanged;
    }
    m_lastSystemProposal = proposal;
    m_hasBase = true;
}

inline void MiniAspectTracker::noteWrite(const QSize &actual) {
    if (m_expectedValid && actual == m_expectedWrite) {
        m_expectedValid = false;
        m_expectedWrite = QSize();
        return; // 自己的写回：系统基准不动
    }
    reset(); // 外部程序性定尺：观察基准作废
}

inline QSize MiniAspectTracker::targetFor(const QSize &proposal, double ratio,
                                          int minVideoWidth) const {
    // 派生在视频域：驱动轴那一轴取提案、另一轴按比反推；下限只钳宽、钳后按宽定高
    const QSize video = FrameMetrics::miniVideoSize(proposal);
    int videoWidth = m_widthDriven ? video.width() : qRound(video.height() * ratio);
    videoWidth = qMax(videoWidth, minVideoWidth);
    return FrameMetrics::miniClientSizeForVideoWidth(videoWidth, ratio);
}

inline void MiniAspectTracker::reset() {
    m_lastSystemProposal = QSize();
    m_hasBase = false;
    m_expectedWrite = QSize();
    m_expectedValid = false;
    m_widthDriven = true;
}
