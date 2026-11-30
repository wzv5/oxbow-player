#include "pch.h"

#include "ui/ThumbWindow.h"

ThumbWindow::ThumbWindow(QWidget *parent) : QWidget(parent) {
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_ShowWithoutActivating);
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

    // N191：宿主形态随视频面定形——构造期后端尚未定案、首次 show 必晚于本函数。wid 支
    // 沿用顶层工具窗；OpenGL 支改为普通子件（QOpenGLWidget 自带独立 context 与 FBO，
    // 无须原生子窗，而设 WA_NativeWindow 会触发主窗 native 兄弟传染）。转子件会 hide()
    // 并经平台销毁重建窗口，故须在视频面出生之前生效
    const bool topLevelForm = backend != Backend::OpenGL;
    if (isWindow() != topLevelForm)
        setWindowFlags((windowFlags() & ~Qt::WindowType_Mask) |
                       (topLevelForm ? Qt::Tool : Qt::WindowFlags()));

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
