#include "ChapterSlider.h"
#include "pch.h"

ChapterSlider::ChapterSlider(QWidget *parent) : QSlider(parent) {}

void ChapterSlider::setMarkTimes(const QList<double> &times) {
    if (m_markTimes == times)
        return;
    m_markTimes = times;
    m_layerDirty = true;
    update();
}

void ChapterSlider::setDuration(double duration) {
    if (m_duration == duration)
        return;
    m_duration = duration;
    m_layerDirty = true;
    update();
}

// 两端点取自样式：量程两端各回一次手柄矩形。手柄多长、按方向怎么镜像都由样式
// 自己算，这里不硬认定 PM_SliderLength
ChapterSlider::Geometry ChapterSlider::geometry() const {
    Geometry g;
    QStyleOptionSlider opt;
    initStyleOption(&opt);
    g.groove = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
    if (g.groove.isEmpty())
        g.groove = rect(); // 样式只给空矩形时，纵向基准退回控件矩形
    auto handleCenterX = [this, &opt](int position) {
        QStyleOptionSlider o = opt;
        o.sliderPosition = position;
        return style()
            ->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderHandle, this)
            .center()
            .x();
    };
    g.handleMinX = handleCenterX(opt.minimum);
    g.handleMaxX = handleCenterX(opt.maximum);
    return g;
}

int ChapterSlider::xAt(const Geometry &g, double fraction) {
    const int span = g.handleMaxX - g.handleMinX;
    return g.handleMinX + qRound(qBound(0.0, fraction, 1.0) * span);
}

double ChapterSlider::fractionAt(const Geometry &g, int x) {
    const int span = g.handleMaxX - g.handleMinX;
    if (span == 0)
        return 0.0; // 不可换算由调用方按两端点相等挡掉
    return qBound(0.0, double(x - g.handleMinX) / double(span), 1.0);
}

double ChapterSlider::timeAtGlobalX(int globalX) const {
    if (m_duration <= 0.0)
        return -1.0;
    const Geometry g = geometry();
    if (g.handleMinX == g.handleMaxX)
        return -1.0; // 控件过窄或量程退化
    return m_duration * fractionAt(g, mapFromGlobal(QPoint(globalX, 0)).x());
}

void ChapterSlider::changeEvent(QEvent *event) {
    QSlider::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
        m_layerDirty = true; // 标记颜色取自调色板，行程取自样式
        update();
    }
}

// 只比尺寸与 DPR：几何不进判据，否则每次重绘都要重算一遍 subControlRect
bool ChapterSlider::layerNeedsRebuild() const {
    return m_layerDirty || m_layerSize != size() || !qFuzzyCompare(m_layerDpr, devicePixelRatioF());
}

void ChapterSlider::rebuildMarksLayer() {
    // 先登记层键再判断画不画：空图层（无标记 / 几何无效）同样算建过，
    // 否则每次重绘都会重算一遍几何
    const qreal dpr = devicePixelRatioF();
    m_layerDirty = false;
    m_layerSize = size();
    m_layerDpr = dpr;
    // 按物理像素建图后声明 DPR：Qt 在 QPainter 构造时按设备当时的 DPR 装缩放，
    // 顺序不能倒，绘制仍写逻辑坐标
    m_marksLayer = QPixmap(QSize(qCeil(width() * dpr), qCeil(height() * dpr)));
    if (m_marksLayer.isNull())
        return;
    m_marksLayer.fill(Qt::transparent);
    m_marksLayer.setDevicePixelRatio(dpr);
    if (m_duration <= 0.0 || height() < 8 || width() < 10)
        return;
    const Geometry g = geometry();
    if (g.handleMinX == g.handleMaxX)
        return;
    QColor col = palette().color(QPalette::Highlight);
    if (!col.isValid() || col.alpha() == 0)
        col = palette().color(QPalette::WindowText); // 兜底也走角色值，不自备定色
    QPainter p(&m_marksLayer);
    p.setPen(QPen(col.darker(130), 1));
    p.setBrush(col);
    p.setRenderHint(QPainter::Antialiasing, true);
    // 三角形半宽 5，越界判据是控件矩形，常态下钳制不生效
    const int cxMin = rect().left() + 5;
    const int cxMax = rect().right() - 4;
    // 尖端贴控件底：groove 撑满整行时 apex 会越界，改按控件底反推 7px
    int apex = g.groove.bottom() + 1;
    if (apex + 7 > height())
        apex = height() - 8;
    for (double t : m_markTimes) {
        if (t < 0.0 || t > m_duration)
            continue;
        const int cx = qBound(cxMin, xAt(g, t / m_duration), cxMax);
        QPolygon poly;
        poly << QPoint(cx, apex) << QPoint(cx - 5, apex + 7) << QPoint(cx + 5, apex + 7);
        p.drawPolygon(poly);
    }
}

void ChapterSlider::paintEvent(QPaintEvent *event) {
    Q_UNUSED(event);
    if (m_markTimes.isEmpty() || m_duration <= 0.0) {
        QSlider::paintEvent(event);
        return;
    }
    if (layerNeedsRebuild())
        rebuildMarksLayer();
    QPainter p(this);
    if (!m_marksLayer.isNull())
        p.drawPixmap(0, 0, m_marksLayer);
    // 一次全量绘制轨道与手柄：分两次时单独画手柄会触发 Vista 样式慢路径，
    // 鼠标高频重绘下吃满单核（N15）
    QStyleOptionSlider opt;
    initStyleOption(&opt);
    opt.subControls = QStyle::SC_SliderGroove | QStyle::SC_SliderHandle;
    style()->drawComplexControl(QStyle::CC_Slider, &opt, &p, this);
}
