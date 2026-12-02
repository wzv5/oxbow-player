#include "pch.h"

#include "ui/VideoSurface.h"

#include "ui/GlVideoSurface.h"
#if !defined(Q_OS_MACOS)
#include "ui/WidVideoSurface.h"
#endif

VideoSurface::VideoSurface(QWidget *parent) : QWidget(parent) {
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::black);
    setPalette(pal);
    setAcceptDrops(true);
    setFocusPolicy(Qt::TabFocus);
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
#ifdef Q_OS_MACOS
    // N196：macOS 只有 render API 一条路，wid 面不入源；请求什么后端都落 GL 面
    Q_UNUSED(backend);
    return new GlVideoSurface(parent);
#else
    if (backend == Backend::OpenGL)
        return new GlVideoSurface(parent);
    return new WidVideoSurface(parent);
#endif
}
