#pragma once
#include "pch.h"

class ChapterSlider : public QSlider {
    Q_OBJECT
  public:
    explicit ChapterSlider(QWidget *parent = nullptr);
    void setMarkTimes(const QList<double> &times);
    void setDuration(double duration);
    // 全局 X → 悬停时刻（秒）；纯几何换算、无状态、不发信号，时长未定返回 -1（N107）
    double timeAtGlobalX(int globalX) const;

  protected:
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;

  private:
    // 手柄中心的行程，即 QSlider 画手柄、判点击的那一段；只作水平滑条用
    struct Geometry {
        QRect groove;       // 只服务纵向基准
        int handleMinX = 0; // 手柄中心在量程 minimum 处的 x
        int handleMaxX = 0; // 手柄中心在量程 maximum 处的 x
    };
    Geometry geometry() const;
    // 比例 ↔ 手柄中心 x，越界钳到端点。取整与 QSlider 定手柄位同口径，
    // 使同一比例下标记与手柄落在同一像素
    static int xAt(const Geometry &g, double fraction);
    static double fractionAt(const Geometry &g, int x);

    bool layerNeedsRebuild() const;
    // 预渲染标记层，热路径只 blit
    void rebuildMarksLayer();

    QList<double> m_markTimes;
    double m_duration = 0.0;
    bool m_layerDirty = true; // 标记 / 时长 / 调色板 / 样式变化后置位
    QPixmap m_marksLayer;     // 可为空：空内容不等于层过期，判据只看层键
    QSize m_layerSize;        // 层键：建层时的逻辑尺寸
    qreal m_layerDpr = 0.0;   // 层键：建层时的 DPR
};
