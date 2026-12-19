#pragma once

#include "pch.h"

#include "singleinstance/MultiOpenMode.h"

// N225：通道名 = 用户标识 + 核心模块规范路径的稳定哈希，不含配置目录 / 版本 /
// 启动参数，不同核心路径即不同单实例域。路径归一（绝对化 + 短路径展开 +
// 大小写按平台文件系统敏感性）是必须的：同一文件两种拼写哈希成两个域会让
// 单实例静默失效；AppImage 用 $APPIMAGE 而非内部临时挂载路径（后者每次启动都变）。
class InstanceChannel : public QObject {
    Q_OBJECT

  public:
    // NoListener 与 Unreachable 的区分决定能否清理端点重听：前者确认无监听者，
    // 后者无法确认端点已陈旧，清理会误伤活跃实例。Failed 是已连接后的失败，
    // 须报错退出且不回退自身播放。
    enum class ForwardResult { Acked, NoListener, Unreachable, Failed };

    // 只兜病理等待：对不存在的端点立即失败、对在听端点即刻接通，上限不构成
    // 常规启动延迟。Windows 的 waitForConnected 忽略毫秒参数，接受该平台差异。
    static constexpr int kConnectTimeoutMs = 50;
    static constexpr int kAckTimeoutMs = 3000;

    // 派生失败（用户标识或核心模块路径不可得）交空串，调用方按无通道回退
    static QString channelName();

    // 仅限再连确认无监听者后调用；Windows 为空操作（命名管道随进程消失）
    static void removeStaleEndpoint();

    // files 空表即唤起请求。收到回执后本进程让出置前权：主实例没有置前权，
    // 不让权则恢复激活退化为任务栏闪烁。
    static ForwardResult forward(const QStringList &files);

    // 只做发起进程事实转换：本地相对路径按发起方 CWD 转绝对（接收方无从还原）。
    // 过滤与入口定形统一在接收端做——通道是公开的，载荷不保证来自本程序实例。
    static QStringList resolveForwardPaths(const QStringList &files);

    // 只连不发：切档探测不能唤醒对端主窗，故不发送任何载荷
    static ForwardResult probeListener();

    explicit InstanceChannel(MultiOpen::Mode initialMode, QObject *parent = nullptr);

    // 收件时快照模式随请求入队，已入队请求不受后续切档影响
    MultiOpen::Mode mode() const { return m_mode; }
    void applyMode(MultiOpen::Mode newMode);

    bool startListening();
    void stopListening();
    bool isListening() const;

    // attach 失败（vo 置 null）也放行，否则已入队请求滞留队列
    void releaseGate();
    bool gateReleased() const { return m_gateReleased; }

    // 投递节奏由执行方驱动：requestReady 发一条，执行完 finishRequest 投下一条；
    // 他 tab 批次在途时 deferRequest 挂起队首，忙结后 resumeDeferred 重投。
    void finishRequest();
    void deferRequest();
    void resumeDeferred();

    // 本进程内提交（macOS QFileOpenEvent）与转发请求同队同门控，执行面不另立一套
    void submitLocalRequest(const QStringList &files);

  signals:
    // mode 是接收时快照；files 空表只恢复、激活主窗
    void requestReady(const QStringList &files, MultiOpen::Mode mode);

  private slots:
    void onNewConnection();
    void onSocketReadyRead();
    void onSocketDisconnected();

  private:
    struct Pending {
        QStringList files;
        MultiOpen::Mode mode;
    };

    void enqueueRequest(const QStringList &files);
    void pump();

    MultiOpen::Mode m_mode;
    QLocalServer *m_server = nullptr;          // 仅主实例创建
    QHash<QLocalSocket *, QByteArray> m_inbox; // 收件缓冲，一行一请求
    QList<Pending> m_queue;                    // 到达序，队首可能正在投递 / 被挂起
    bool m_gateReleased = false;
    bool m_inFlight = false; // 队首已投递执行方（含被 deferRequest 挂起的）
    bool m_deferred = false; // 队首被挂起，等 resumeDeferred 重投
};
