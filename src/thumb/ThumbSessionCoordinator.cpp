#include "pch.h"

#include "Logging.h"
#include "platform/PlatformPolicy.h"
#include "thumb/ThumbEngine.h"
#include "thumb/ThumbSessionCoordinator.h"
#include "ui/ChapterSlider.h"
#include "ui/ThumbWindow.h"
#include "ui/VideoSurface.h"

namespace {

// dwell：光标进滑条后停留此时长才建窗建核
constexpr int kHoverDwellMs = 200;
// 宽限：离开后保留此时长，期间回落即续；到期复核光标，仍在热区即自续同一节拍
constexpr int kHoverGraceMs = 500;
// 会话期光标轮询间隔：热区的上下外扩段都不在任何带 tracking 的控件内，光标在那
// 两段移动不产生 MouseMove，seek 与重定位靠本节拍的轮询驱动
constexpr int kHoverPollMs = 30;
// 热区纵向：滑条上下各外扩的宽度（逻辑 px，两向同值——纵向正是用户找落点的那一度）
constexpr int kHoverBandPx = 8;
// 缩略图窗下沿与热区上沿的间隙（逻辑 px）：窗锚在带顶之上，热区因此不与窗矩形重叠，
// 光标不会停在"自己刚建出来的窗口"上
constexpr int kHoverGapPx = 2;
// 缩略图内接框边长（逻辑 px，固定一档）：等于迷你默认视频区宽的一半，不随主窗
// 尺寸与全屏切换变化
constexpr int kThumbBoxPx = 200;

} // namespace

// N107：进度条悬停会话机。Enter / Leave / MouseMove 即全部输入，过滤器只观察不消费；
// dwell 到期建核，离开走宽限复核，轮询兜事件盲区；sessionEnded 按代次校验后才隐藏窗口

ThumbSessionCoordinator::ThumbSessionCoordinator(ChapterSlider *slider, QWidget *mainWindow,
                                                 std::shared_ptr<StreamRelay> relay,
                                                 QObject *parent)
    : QObject(parent), m_slider(slider), m_main(mainWindow) {
    // 引擎跑专属线程（无 parent，随 finished 的 deleteLater 收尾，析构在引擎线程内
    // 执行使 core 拆解不落 GUI 线程）；窗口与会话机留 GUI 线程。relay 与主 core 同一
    // 实例（端点表不分份）
    m_thread = new QThread(this);
    m_thread->setObjectName(QStringLiteral("thumb-engine"));
    m_engine = new ThumbEngine(std::move(relay));
    m_engine->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_engine, &QObject::deleteLater);
    m_thread->start();
    m_window = new ThumbWindow(mainWindow);

    m_slider->installEventFilter(this);
    m_dwellTimer = new QTimer(this);
    m_dwellTimer->setSingleShot(true);
    m_dwellTimer->setInterval(kHoverDwellMs);
    connect(m_dwellTimer, &QTimer::timeout, this, [this] {
        if (m_state != State::DwellPending)
            return;
        m_state = State::Idle;
        buildSession(); // 条件不成立即静默不建
    });
    m_graceTimer = new QTimer(this);
    m_graceTimer->setSingleShot(true);
    m_graceTimer->setInterval(kHoverGraceMs);
    connect(m_graceTimer, &QTimer::timeout, this, [this] {
        if (m_state != State::Active)
            return;
        if (hotBand().contains(QCursor::pos())) {
            m_graceTimer->start(); // 自续同一节拍：画面保持，不 seek 不重建
            return;
        }
        m_pollTimer->stop();
        m_state = State::Idle;
        QMetaObject::invokeMethod(
            m_engine, [e = m_engine] { e->endSession(); }, Qt::QueuedConnection);
    });
    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(kHoverPollMs);
    connect(m_pollTimer, &QTimer::timeout, this, [this] {
        if (m_state != State::Active)
            return;
        // 轮询兜事件盲区：热区的上下外扩段都不在任何带 tracking 的控件内，光标
        // 在那两段移动不产生 MouseMove，seek 与重定位只靠轮询驱动
        const QPoint cursor = QCursor::pos();
        // 滑条被隐藏（小窗态整条底部条 hide）：宿主窗不随之隐藏，而复核读到的
        // 是陈旧几何、判"仍在带内"会自续成永不销毁 —— 当场收
        if (!m_slider->isVisible()) {
            invalidateSession();
            return;
        }
        if (!hotBand().contains(cursor))
            return;
        const double t = m_slider->timeAtGlobalX(cursor.x());
        if (t >= 0.0) {
            QMetaObject::invokeMethod(
                m_engine, [e = m_engine, t] { e->seekTo(t); }, Qt::QueuedConnection);
        }
        positionWindow(cursor);
    });
    connect(m_engine, &ThumbEngine::sessionEnded, this,
            [this](quint64 seq) { handleSessionEnded(seq); });
    connect(m_engine, &ThumbEngine::sessionStopped, this, [this] {
        if (!m_awaitingStop)
            return;
        m_awaitingStop = false;
        m_engineStopped = true;
        m_window->hide();
        emit stopped();
    });
}

ThumbSessionCoordinator::~ThumbSessionCoordinator() {
    Q_ASSERT(m_engineStopped);
    stopThread();
}

void ThumbSessionCoordinator::setBackend(Backend backend) { m_window->setBackend(backend); }

bool ThumbSessionCoordinator::shutdown() {
    if (m_awaitingStop)
        return false;
    m_awaitingStop = true;
    m_shuttingDown = true;
    m_dwellTimer->stop();
    m_graceTimer->stop();
    m_pollTimer->stop();
    m_state = State::Idle;
    // 引擎已收口（启动失败走过 abortStartup 后仍收到 SHUTDOWN 的时序）就没有
    // sessionStopped 会来，当场告诉调用方走出口
    if (!m_engine || m_engineStopped) {
        m_engineStopped = true;
        return true;
    }
    QMetaObject::invokeMethod(
        m_engine, [engine = m_engine] { engine->endSession(); }, Qt::QueuedConnection);
    return false;
}

void ThumbSessionCoordinator::abortStartup() {
    m_shuttingDown = true;
    m_dwellTimer->stop();
    m_graceTimer->stop();
    m_pollTimer->stop();
    m_state = State::Idle;
    // 只在事件线程启动前走：缩略图会话无从开始，引擎不会反过来 blocking 等 GUI
    if (m_engine && !m_engineStopped) {
        QMetaObject::invokeMethod(
            m_engine, [engine = m_engine] { engine->endSession(); }, Qt::BlockingQueuedConnection);
        m_engineStopped = true;
    }
    m_window->hide();
    stopThread();
}

void ThumbSessionCoordinator::setEnabled(bool on) {
    m_enabled = on;
    if (!on)
        invalidateSession(); // 关：当场收掉在飞会话；开：下一次悬停即生效
}

void ThumbSessionCoordinator::setSource(const QString &path, bool allowed) {
    m_sourcePath = path;
    m_allowed = allowed;
}

void ThumbSessionCoordinator::setDuration(double v) { m_duration = v; }

void ThumbSessionCoordinator::setVideoSize(int w, int h) {
    m_videoW = w;
    m_videoH = h;
}

// 换文件 / 停止 / 空闲：当场收掉在飞会话（dwell 一并取消）——旧条目的画面
// 不跨文件残留；引擎调用幂等，重复调用安全
void ThumbSessionCoordinator::invalidateSession() {
    m_dwellTimer->stop();
    m_graceTimer->stop();
    m_pollTimer->stop();
    if (m_state != State::Idle) {
        m_state = State::Idle;
        QMetaObject::invokeMethod(
            m_engine, [e = m_engine] { e->endSession(); }, Qt::QueuedConnection);
    }
}

// 无事件的"已离开"（全屏控制带浮窗收起、滑条被隐藏或重挂、主窗挪位）：
// dwell 取消；会话期起宽限复核——带随几何实时重算，光标若仍在带内自续
void ThumbSessionCoordinator::notifyLeft() {
    if (m_state == State::DwellPending) {
        m_dwellTimer->stop();
        m_state = State::Idle;
    } else if (m_state == State::Active) {
        m_graceTimer->start();
    }
}

// 引擎 sessionEnded 回执：core 已拆完，此刻才可隐藏窗口。回执带代次，只认
// 当前在飞那一场——上一场 core 的迟到回执不得收掉刚建好的新窗口
void ThumbSessionCoordinator::handleSessionEnded(quint64 seq) {
    if (seq != m_sessionSeq)
        return;
    m_window->hide();
    m_pollTimer->stop();
    if (m_state == State::Active)
        m_state = State::Idle;
}

bool ThumbSessionCoordinator::eventFilter(QObject *watched, QEvent *event) {
    if (watched != m_slider)
        return QObject::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::Enter:
        OXBOW_LOG_DEBUG() << "thumb enter state=" << int(m_state);
        if (m_state == State::Active)
            m_graceTimer->stop(); // 回到滑条即继续
        else if (m_state == State::Idle) {
            m_state = State::DwellPending;
            m_dwellTimer->start(); // dwell 只在 Enter 那一刻起，不重复起
        }
        break;
    case QEvent::Leave:
        if (m_state == State::DwellPending) {
            m_dwellTimer->stop();
            m_state = State::Idle;
        } else if (m_state == State::Active) {
            m_graceTimer->start(); // 到期复核兜底，期间回落即取消
        }
        break;
    case QEvent::MouseMove:
        if (m_state == State::Active) {
            const QPoint cursor = QCursor::pos();
            const double t = m_slider->timeAtGlobalX(cursor.x());
            if (t >= 0.0) {
                QMetaObject::invokeMethod(
                    m_engine, [e = m_engine, t] { e->seekTo(t); }, Qt::QueuedConnection);
            }
            positionWindow(cursor);
        }
        break;
    default:
        break;
    }
    return false;
}

// 热区：滑条全局矩形纵向上下各外扩 bandPx、横向不扩
QRect ThumbSessionCoordinator::hotBand() const {
    const int band = kHoverBandPx;
    return QRect(m_slider->mapToGlobal(QPoint(0, 0)), m_slider->size()).adjusted(0, -band, 0, band);
}

void ThumbSessionCoordinator::buildSession() {
    if (m_shuttingDown)
        return;
    // 诊断日志（thumb）：一次悬停一行，列全部闸口取值，失败定位用
    OXBOW_LOG_DEBUG() << "thumb build"
                      << "enabled=" << m_enabled << "allowed=" << m_allowed
                      << "path=" << m_sourcePath << "dur=" << m_duration
                      << "slider=" << m_slider->isVisible() << m_slider->isEnabled();
    if (!m_enabled || !m_allowed || m_sourcePath.isEmpty() || m_duration <= 0.0)
        return;
    if (!m_slider->isVisible() || !m_slider->isEnabled())
        return; // 小窗 / 停止态滑条不可见不可用，悬停无从发生
    const QPoint cursor = QCursor::pos();
    if (!hotBand().contains(cursor))
        return; // dwell 期光标可能已离开
    const double start = m_slider->timeAtGlobalX(cursor.x());
    if (start < 0.0)
        return;
    if (!m_window->videoSurface())
        return; // 目标后端没建出视频面：不显示缩略图，也不起会话
    const int box = kThumbBoxPx;
    QSize size(box, box);
    if (m_videoW > 0 && m_videoH > 0) {
        // 按片源宽高比内接、不留黑边；极宽片源缩成扁条是正确结果（N68 纪律同源）
        const double scale = qMin(double(box) / m_videoW, double(box) / m_videoH);
        size = QSize(qMax(1, qRound(m_videoW * scale)), qMax(1, qRound(m_videoH * scale)));
    }
    m_window->resize(size);
    positionWindow(cursor);
    m_window->show();  // show 必须早于 VO 开始渲染（N103 纪律①），引擎调用为
    m_window->raise(); // 队列投递，show 先于 loadfile 落地有保证
    // 引擎调用一律队列投递（引擎 affine 专属线程，mpv_command 的同步阻塞
    // 不得落 GUI 线程）；functor 形态免 metatype 注册。代次随会话递增，回执
    // 按号比对
    const quint64 seq = ++m_sessionSeq;
    auto *surface = m_window->videoSurface();
    const WId wid = surface->nativeHandle();
    const bool x11Egl = Platform::needsX11Egl(surface->backend());
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, seq, surface, wid, x11Egl, path = m_sourcePath, start] {
            e->startSession(seq, surface, wid, x11Egl, path, start);
        },
        Qt::QueuedConnection);
    m_state = State::Active;
    m_pollTimer->start();
}

// 水平以光标为中心夹在主窗内；垂直锚在热区上沿之上——窗下沿 = 带顶 −
// kHoverGapPx（让开的间隙，与热区不与窗口矩形重叠同源）
void ThumbSessionCoordinator::positionWindow(const QPoint &cursor) {
    // N191：宿主是主窗内普通子件（OpenGL）时 move() 落父窗局域坐标——边界取主窗矩形、
    // 光标与带顶各折一次局域；顶层形态沿用全局口径（frameGeometry 与光标同空间）
    const bool childForm = !m_window->isWindow();
    const QRect bounds = childForm ? m_main->rect() : m_main->frameGeometry();
    const QPoint pos = childForm ? m_main->mapFromGlobal(cursor) : cursor;
    const int x = qBound(bounds.left(), pos.x() - m_window->width() / 2,
                         bounds.right() - m_window->width() + 1);
    // 带顶是水平线，折一次只取 y
    const int bandTop =
        childForm ? m_main->mapFromGlobal(QPoint(0, hotBand().top())).y() : hotBand().top();
    const int y = bandTop - kHoverGapPx - m_window->height();
    if (m_window->geometry().topLeft() == QPoint(x, y))
        return; // 光标静止的轮询节拍不空转 SetWindowPos
    m_window->move(x, y);
}

void ThumbSessionCoordinator::stopThread() {
    if (m_thread) {
        m_thread->quit();
        m_thread->wait();
    }
}
