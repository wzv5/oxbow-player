// 断言数值按 windowBorderWidth=1 / miniTitleBarHeight=24（窗框 = 2×26）、
// windowResizeBand=6 与 16:9 比例手工推得，常量改动须同步重推

#include "pch.h"

#include <QtTest/QtTest>

#include "Constants.h"
#include "ui/FrameMetrics.h"

using namespace FrameMetrics;

class TestFrameMetrics : public QObject {
    Q_OBJECT

  private slots:
    // 窗框尺寸与两组互逆换算（含奇数尺寸往返）
    void frameSizeAndInverse();
    // 右缘拖拽：宽为准反推高；反推轴（高）以中线为锚
    void rightEdgeDragWidthDriven();
    // 纯上缘拖拽：高为准反推宽、被拖轴对边为锚；等比提案幂等
    void topEdgeDragHeightDriven();
    // 视频区宽下限钳制（minWidth 语义钉为视频区宽）
    void minWidthClamp();
    // 工作区上限钳制（视频域扣窗框）与越界最小移动钳回
    void workAreaCapAndPositionClamp();
    // 吸附：带内贴齐、带外空转、角部两轴同贴、越过工作区不钳回（N68 第 8 条）
    void snapping();
    // 左缘拖拽：宽为准、被拖轴对边（右缘）为锚，最小宽钳制后右缘不动
    void leftEdgeDragAnchorsRight();
    // 下缘拖拽：高为准、被拖轴对边（上缘）为锚；等比提案幂等
    void bottomEdgeDragIdempotent();
    // 左上角：两轴各以对边为锚（右缘 + 下缘固定）
    void topLeftCornerAnchorsOpposite();
    // 热区边组合：四边 strip / 四角双向 / 角优先于边 / 中心空
    void hotZones();
    // 视频宽 + 比 → 客户区单点换算（互逆、非 16:9、1px 取整、下限钳宽后两轴自洽）
    void clientSizeForVideoWidth();
    // N219：外框中心锚定——整数中心严格不变、连续往返零漂移
    void centeredAnchorKeepsCenter();
    // N219：中心锚定与最小移动钳回组合（不越界 / 四向越界 / 两轴独立 / 窗口大于工作区）
    void centeredAnchorClampsIntoWorkArea();
    // N219：工作区非零原点（副屏）——钳回贴该屏边界，退化落点不是 (0,0)
    void centeredAnchorOnOffsetWorkArea();

  private:
    static const QRect &workArea(); // 逻辑工作区 (0,0,1920,1040)
    static double ratio();          // 16:9
};

const QRect &TestFrameMetrics::workArea() {
    static const QRect kWork(0, 0, 1920, 1040);
    return kWork;
}

double TestFrameMetrics::ratio() { return 400.0 / 225.0; }

void TestFrameMetrics::frameSizeAndInverse() {
    QCOMPARE(miniFrameSize(), QSize(2 * App::windowBorderWidth(),
                                    2 * App::windowBorderWidth() + App::miniTitleBarHeight()));
    const QSize video(400, 225);
    const QSize client = miniClientSize(video);
    QCOMPARE(client, QSize(402, 251));
    QCOMPARE(miniVideoSize(client), video);
    // 奇数尺寸往返不失真
    const QSize odd(331, 217);
    QCOMPARE(miniVideoSize(miniClientSize(odd)), odd);
}

void TestFrameMetrics::rightEdgeDragWidthDriven() {
    // 提案：右缘外扩至 500 宽（(100,100,500,257)）→ cw = 498 → chTrue = round(498/r) = 280；
    // 右缘拖拽左缘不动（对边为锚），高为反推轴以中线为锚（cy = 228 → top = 75）
    const QRect fixed =
        miniResizedRect(QRect(100, 100, 500, 257), Qt::RightEdge, ratio(), 200, workArea());
    QCOMPARE(fixed, QRect(100, 75, 500, 306));
}

void TestFrameMetrics::topEdgeDragHeightDriven() {
    // 等比提案原样返回（幂等）：窗口 (100,50,402,251) 上缘上移后仍恰为 16:9
    const QRect raw(100, 50, 402, 251);
    QCOMPARE(miniResizedRect(raw, Qt::TopEdge, ratio(), 200, workArea()), raw);
    // 非等比提案：高为准反推宽（cwTrue = round(574*r) = 1020），上缘拖拽下缘不动
    // （对边为锚：top = 80+600-26-574 = 80），宽为反推轴中线锚（cx = 304 → 左出界，
    // 钳回 0）
    const QRect fixed =
        miniResizedRect(QRect(100, 80, 408, 600), Qt::TopEdge, ratio(), 200, workArea());
    QCOMPARE(fixed, QRect(0, 80, 1022, 600));
}

void TestFrameMetrics::minWidthClamp() {
    // 拖窄到 60 宽提案：cw = 58 < 200 → 视频区宽钳到 200 → 窗口宽 202；
    // 右缘拖拽左缘不动；高 = 26 + round(200/r) = 26 + 113 = 139（中线锚）
    const QRect fixed =
        miniResizedRect(QRect(100, 100, 60, 257), Qt::RightEdge, ratio(), 200, workArea());
    QCOMPARE(fixed.left(), 100);
    QCOMPARE(fixed.width(), 202);
    QCOMPARE(fixed.height(), 139);
}

void TestFrameMetrics::workAreaCapAndPositionClamp() {
    // 宽超上限：cw = 2998 → 钳到 round(maxVideoH*r) = 1803（16:9 下高上限先绑定）
    // → 窗口 1805×1040；右缘拖拽左缘 300 不动 → 右缘出界 2105 > 1920 → 最小移动钳回 115
    const QRect fixed =
        miniResizedRect(QRect(300, 100, 3000, 257), Qt::RightEdge, ratio(), 200, workArea());
    QCOMPARE(fixed.width(), 1805);
    QCOMPARE(fixed.height(), 1040);
    QCOMPARE(fixed.left(), 115);
}

void TestFrameMetrics::snapping() {
    // 左缘带内（dLeft = 10 ≤ 16）：贴 0
    QCOMPARE(miniSnappedTopLeft(QRect(10, 500, 408, 257), workArea(), 16), QPoint(0, 500));
    // 带外（dLeft = 20 > 16）：空转
    QCOMPARE(miniSnappedTopLeft(QRect(20, 500, 408, 257), workArea(), 16), QPoint(20, 500));
    // 角部两轴同贴
    QCOMPARE(miniSnappedTopLeft(QRect(10, 8, 408, 257), workArea(), 16), QPoint(0, 0));
    // 右缘带内：右缘距工作区右界 10 → 右移 10 贴齐
    QCOMPARE(miniSnappedTopLeft(QRect(1502, 500, 408, 257), workArea(), 16), QPoint(1512, 500));
    // 底缘带内：距底 12 → 下移 12 贴齐
    QCOMPARE(miniSnappedTopLeft(QRect(100, 771, 408, 257), workArea(), 16), QPoint(100, 783));
    // 越过左界（dLeft < 0）：不钳回——用户拖出工作区不拽回（N68 第 8 条裁决）
    QCOMPARE(miniSnappedTopLeft(QRect(-5, 500, 408, 257), workArea(), 16), QPoint(-5, 500));
}

void TestFrameMetrics::leftEdgeDragAnchorsRight() {
    // 拖窄到 60 宽提案：cw = 58 < 200 → 视频区宽钳到 200 → 窗口宽 202；左缘拖拽
    // 右缘不动（右缘 360 固定 → 左缘 360-202 = 158）；高 = 26 + round(200/r) = 139，
    // 反推轴（高）中线锚（cy = 228 → top = 228-69 = 159）
    const QRect fixed =
        miniResizedRect(QRect(300, 100, 60, 257), Qt::LeftEdge, ratio(), 200, workArea());
    QCOMPARE(fixed, QRect(158, 159, 202, 139));
}

void TestFrameMetrics::bottomEdgeDragIdempotent() {
    // 等比提案原样返回（幂等）：下缘拖拽上缘不动（top = 50），宽为反推轴中线锚
    // （cx = 301 → left = 301-201 = 100）
    const QRect raw(100, 50, 402, 251);
    QCOMPARE(miniResizedRect(raw, Qt::BottomEdge, ratio(), 200, workArea()), raw);
}

void TestFrameMetrics::topLeftCornerAnchorsOpposite() {
    // 左上角：宽为准（含左边即宽驱动），两轴各以对边为锚——右缘 360 固定 → 左 158，
    // 下缘 357 固定 → 上 357-139 = 218；最小宽钳到 200 → 窗口 202×139
    const QRect fixed = miniResizedRect(QRect(300, 100, 60, 257), Qt::TopEdge | Qt::LeftEdge,
                                        ratio(), 200, workArea());
    QCOMPARE(fixed, QRect(158, 218, 202, 139));
}

void TestFrameMetrics::hotZones() {
    const QSize win(800, 600);                                  // band = 6，角 = 12
    QCOMPARE(hotZoneEdges(win, QPoint(400, 300)), Qt::Edges()); // 中心空
    QCOMPARE(hotZoneEdges(win, QPoint(3, 300)), Qt::Edges(Qt::LeftEdge));
    QCOMPARE(hotZoneEdges(win, QPoint(797, 300)), Qt::Edges(Qt::RightEdge));
    QCOMPARE(hotZoneEdges(win, QPoint(400, 3)), Qt::Edges(Qt::TopEdge));
    QCOMPARE(hotZoneEdges(win, QPoint(400, 597)), Qt::Edges(Qt::BottomEdge));
    QCOMPARE(hotZoneEdges(win, QPoint(5, 5)), Qt::Edges(Qt::LeftEdge | Qt::TopEdge));
    QCOMPARE(hotZoneEdges(win, QPoint(795, 5)), Qt::Edges(Qt::RightEdge | Qt::TopEdge));
    QCOMPARE(hotZoneEdges(win, QPoint(5, 595)), Qt::Edges(Qt::LeftEdge | Qt::BottomEdge));
    QCOMPARE(hotZoneEdges(win, QPoint(795, 595)), Qt::Edges(Qt::RightEdge | Qt::BottomEdge));
    // 角优先于边：(10,3) 落在左角区（x<12）又在上边带（y<6）→ 给双向而非单上
    QCOMPARE(hotZoneEdges(win, QPoint(10, 3)), Qt::Edges(Qt::LeftEdge | Qt::TopEdge));
    // 角区外、边带内：(13,3) x≥12 退出左角区 → 只上边
    QCOMPARE(hotZoneEdges(win, QPoint(13, 3)), Qt::Edges(Qt::TopEdge));
}

void TestFrameMetrics::clientSizeForVideoWidth() {
    // 与 miniVideoSize 互逆：先定宽再取整，往返精确还原（qRound 同参同值）
    const QSize client = miniClientSizeForVideoWidth(400, ratio());
    QCOMPARE(client, QSize(402, 251));
    QCOMPARE(miniVideoSize(client), QSize(400, 225));
    // 非 16:9（4:3）：高按比反推
    QCOMPARE(miniClientSizeForVideoWidth(400, 4.0 / 3.0), QSize(402, 326)); // round(300)=300+26
    QCOMPARE(miniVideoSize(miniClientSizeForVideoWidth(400, 4.0 / 3.0)), QSize(400, 300));
    // 1px 取整：宽 599 → 高 = round(599/r) = 337（599×225/400 = 336.9375）
    QCOMPARE(miniClientSizeForVideoWidth(599, ratio()), QSize(601, 363));
    // 两轴自洽：换算结果按同比再换算不变（钳制语义由调用方先行，本函数无钳）
    const QSize again = miniClientSizeForVideoWidth(miniVideoSize(client).width(), ratio());
    QCOMPARE(again, client);
}

void TestFrameMetrics::centeredAnchorKeepsCenter() {
    const QRect spacious(-10000, -10000, 20000, 20000); // 不触发钳回

    // 偶数边长：中心 = 左上 + 尺寸/2（整数除法），放大/缩小/同尺寸都严格保中心
    const QRect even(100, 100, 800, 450);
    const QPoint evenCenter(even.x() + even.width() / 2, even.y() + even.height() / 2);
    QCOMPARE(evenCenter, QPoint(500, 325));
    QCOMPARE(centeredFrameTopLeft(evenCenter, QSize(1600, 900), spacious), QPoint(-300, -125));
    QCOMPARE(centeredFrameTopLeft(evenCenter, QSize(400, 300), spacious), QPoint(300, 175));
    QCOMPARE(centeredFrameTopLeft(evenCenter, even.size(), spacious), even.topLeft());

    // 奇数边长：同尺寸往返不偏 1px，换算后的整数中心严格回到原值
    const QRect odd(101, 51, 803, 601);
    const QPoint oddCenter(odd.x() + odd.width() / 2, odd.y() + odd.height() / 2);
    QCOMPARE(oddCenter, QPoint(502, 351));
    QCOMPARE(centeredFrameTopLeft(oddCenter, odd.size(), spacious), odd.topLeft());
    const QPoint oddResized = centeredFrameTopLeft(oddCenter, QSize(253, 450), spacious);
    QCOMPARE(oddResized, QPoint(376, 126));
    QCOMPARE(QPoint(oddResized.x() + 253 / 2, oddResized.y() + 450 / 2), oddCenter);

    // 连续往返（16:9 ↔ 竖屏，均偶数边长）：每步重算中心恒等、无累积漂移
    const QSize sizes[] = {QSize(1920, 1080), QSize(608, 1080), QSize(1920, 1080), QSize(800, 600),
                           QSize(1920, 1080)};
    QPoint tl = even.topLeft();
    QSize cur = even.size();
    for (const QSize &next : sizes) {
        const QPoint c(tl.x() + cur.width() / 2, tl.y() + cur.height() / 2);
        QCOMPARE(c, evenCenter);
        tl = centeredFrameTopLeft(c, next, spacious);
        QCOMPARE(QPoint(tl.x() + next.width() / 2, tl.y() + next.height() / 2), evenCenter);
        cur = next;
    }
}

void TestFrameMetrics::centeredAnchorClampsIntoWorkArea() {
    const QRect work = workArea(); // (0,0,1920,1040)

    // 不越界：按中心落位原样返回
    QCOMPARE(centeredFrameTopLeft(QPoint(960, 520), QSize(400, 300), work), QPoint(760, 370));

    // 四向越界：越界多少移多少（只改越界轴）
    QCOMPARE(centeredFrameTopLeft(QPoint(100, 500), QSize(400, 300), work), QPoint(0, 350));
    QCOMPARE(centeredFrameTopLeft(QPoint(1880, 500), QSize(400, 300), work), QPoint(1520, 350));
    QCOMPARE(centeredFrameTopLeft(QPoint(960, 50), QSize(400, 300), work), QPoint(760, 0));
    QCOMPARE(centeredFrameTopLeft(QPoint(960, 1000), QSize(400, 300), work), QPoint(760, 740));

    // 两轴独立：x 越右界、y 越下界，各自按最小量钳回
    QCOMPARE(centeredFrameTopLeft(QPoint(1900, 1000), QSize(400, 300), work), QPoint(1520, 740));

    // 最小移动的 +1 口径：外框恰好贴满时原位，超出 1px 才移 1px
    QCOMPARE(minimalMoveTopLeft(QRect(1520, 740, 400, 300), work), QPoint(1520, 740));
    QCOMPARE(minimalMoveTopLeft(QRect(1521, 741, 400, 300), work), QPoint(1520, 740));

    // 窗口比工作区还大：退化到工作区左上角
    QCOMPARE(centeredFrameTopLeft(QPoint(960, 520), QSize(2200, 1200), work), QPoint(0, 0));
}

void TestFrameMetrics::centeredAnchorOnOffsetWorkArea() {
    // 副屏右置、顶部有栏：合法左上角 x∈[1920,3440]、y∈[40,740]
    const QRect off(1920, 40, 1920, 1000);

    // 不越界：中心照原样保住
    QCOMPARE(centeredFrameTopLeft(QPoint(2880, 540), QSize(400, 300), off), QPoint(2680, 390));

    // 左边界生效：贴工作区左缘而非 0，此时中心不再守恒（钳回优先于保中心）
    QCOMPARE(centeredFrameTopLeft(QPoint(2050, 540), QSize(400, 300), off), QPoint(1920, 390));

    // 右边界 +1 口径在偏移原点下同样成立：恰好贴满不动，越 1px 才移 1px
    QCOMPARE(centeredFrameTopLeft(QPoint(3640, 540), QSize(400, 300), off), QPoint(3440, 390));
    QCOMPARE(centeredFrameTopLeft(QPoint(3641, 540), QSize(400, 300), off), QPoint(3440, 390));

    // 上边界生效：贴工作区上缘而非 0
    QCOMPARE(centeredFrameTopLeft(QPoint(2880, 100), QSize(400, 300), off), QPoint(2680, 40));

    // 两轴同时越界仍各自独立钳回
    QCOMPARE(centeredFrameTopLeft(QPoint(2000, 80), QSize(400, 300), off), QPoint(1920, 40));

    // 窗口比工作区还大：退化落点是该屏左上角，不是屏幕原点
    QCOMPARE(centeredFrameTopLeft(QPoint(2880, 540), QSize(2200, 1200), off), QPoint(1920, 40));
}

QTEST_GUILESS_MAIN(TestFrameMetrics)

#include "tst_FrameMetrics.moc"
