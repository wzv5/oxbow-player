#include "pch.h"

#include "ui/ThumbWindow.h"

ThumbWindow::ThumbWindow(QWidget *parent) : QWidget(parent) {
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_NativeWindow);
    setAutoFillBackground(true);
    QPalette p = palette();
    p.setColor(QPalette::Window, Qt::black);
    setPalette(p);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
}

void ThumbWindow::setBackend(Backend backend) {
    if (m_videoSurface && m_videoSurface->backend() == backend)
        return;

    // 主窗 attach 后才调用，此时没有在飞 core
    if (m_videoSurface) {
        layout()->removeWidget(m_videoSurface);
        m_videoSurface->hide();
        m_videoSurface->deleteLater();
        m_videoSurface = nullptr;
    }
    m_videoSurface = createVideoSurface(this, backend); // 父对象已是本窗，寿命归 Qt
    layout()->addWidget(m_videoSurface);
}
