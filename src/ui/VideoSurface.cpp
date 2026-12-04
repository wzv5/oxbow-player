#include "pch.h"

#include "ui/VideoSurface.h"

#include "ui/GlVideoSurface.h"
#ifndef Q_OS_MACOS
#include "ui/WidVideoSurface.h"
#endif

VideoSurface::VideoSurface(QWidget *parent) : QWidget(parent) {
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::black);
    setPalette(pal);
    setAcceptDrops(true);
    // 焦点基线落本控件。ClickFocus 让 Qt 在投递按下事件前按策略置焦，不依赖过滤器
    // 与自清的先后；不含 StrongFocus，Tab 链候选集不变
    setFocusPolicy(Qt::FocusPolicy(Qt::TabFocus | Qt::ClickFocus));
}

// N156：原生支的指针源 QWindow 装上后终身有效
void VideoSurface::showEvent(QShowEvent *event) {
    if (usesNativeWindow() && !m_pointerSource) {
        winId(); // 保证原生句柄已存在
        m_pointerSource = windowHandle();
        Q_ASSERT(m_pointerSource);
        if (m_pointerSource)
            m_pointerSource->installEventFilter(this);
    }
    QWidget::showEvent(event);
}

// 只认本支来源，避免同一事件出两次流
bool VideoSurface::eventFilter(QObject *watched, QEvent *event) {
    const bool fromSource = usesNativeWindow() ? (watched == m_pointerSource) : (watched == this);
    if (fromSource) {
        switch (event->type()) {
        case QEvent::MouseMove: {
            const auto *me = static_cast<const QMouseEvent *>(event);
            emit pointerMove(me->position());
            break;
        }
        case QEvent::Leave:
            emit pointerLeave();
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

AttachOutcome attachSurface(VideoSurface *surface, mpv_handle *handle, WId nativeHandle) {
    const bool attached = surface->attach(handle, nativeHandle);
    return {attached, !attached && surface->attachPending()};
}

VideoSurface *createVideoSurface(QWidget *parent, Backend backend) {
    // 平台编译期事实只在这里读（N139：mac 无 wid 面），下游按视频面形态判
#ifdef Q_OS_MACOS
    Q_UNUSED(backend);
    return new GlVideoSurface(parent);
#else
    if (backend == Backend::OpenGL)
        return new GlVideoSurface(parent);
    return new WidVideoSurface(parent);
#endif
}
