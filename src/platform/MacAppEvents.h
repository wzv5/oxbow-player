#pragma once

#include <QObject>
#include <QStringList>

#include <functional>

// mac 应用级事件（N139）：Finder 打开与 Cmd+Q 都落在 QApplication 上、与窗口无关，
// 故独立成 qApp 级对象。打开请求在门控开启前只排队：目标尚未装配完，且 stream_cb
// 未注册前不能开流（N52）
class MacAppEvents : public QObject {
  public:
    using OpenHandler = std::function<void(const QStringList &)>;
    using QuitHandler = std::function<void()>; // 走关窗路径

    // 构造即装上 qApp 过滤器：须在 QApplication 之后、exec() 之前
    MacAppEvents(OpenHandler onOpen, QuitHandler onQuit, QObject *parent);
    // 父对象先亡时仍要摘掉 qApp 上的过滤器（qApp 比窗口活得久）
    ~MacAppEvents() override;

    // 此后到达的打开请求直接交 onOpen；排队的一次性交付（空队列即只置位）
    void openGate();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    OpenHandler m_onOpen;
    QuitHandler m_onQuit;
    QStringList m_queue;
    bool m_open = false;
};
