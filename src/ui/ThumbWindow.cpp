#include "pch.h"

#include "ui/ThumbWindow.h"

ThumbWindow::ThumbWindow(QWidget *parent, Backend backend) : QWidget(parent) {
    if (backend != Backend::OpenGL)
        setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAutoFillBackground(true);
    QPalette p = palette();
    p.setColor(QPalette::Window, Qt::black);
    setPalette(p);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_videoSurface = createVideoSurface(this, backend);
    layout->addWidget(m_videoSurface);

    // 子件会随主窗 show 一并现身（默认尺寸黑底），构造期压住，首次悬停才 show
    hide();
}
