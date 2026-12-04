#include "pch.h"

#include "platform/MacAppEvents.h"

MacAppEvents::MacAppEvents(OpenHandler onOpen, QuitHandler onQuit, QObject *parent)
    : QObject(parent), m_onOpen(std::move(onOpen)), m_onQuit(std::move(onQuit)) {
    qApp->installEventFilter(this);
}

MacAppEvents::~MacAppEvents() {
    if (QCoreApplication::instance())
        QCoreApplication::instance()->removeEventFilter(this);
}

void MacAppEvents::openGate() {
    m_open = true;
    if (m_queue.isEmpty())
        return;
    const QStringList pending = std::exchange(m_queue, QStringList());
    m_onOpen(pending);
}

bool MacAppEvents::eventFilter(QObject *watched, QEvent *event) {
    if (watched != qApp)
        return QObject::eventFilter(watched, event);
    if (event->type() == QEvent::FileOpen) {
        const QString file = static_cast<QFileOpenEvent *>(event)->file();
        if (!file.isEmpty()) {
            if (m_open)
                m_onOpen(QStringList{file});
            else
                m_queue.append(file);
        }
        return true;
    }
    // Cmd+Q 转关窗路径走 SHUTDOWN 收口，不经 Qt 默认 terminate，避免跳过落盘与上报收口
    if (event->type() == QEvent::Quit) {
        m_onQuit();
        return true;
    }
    return false;
}
