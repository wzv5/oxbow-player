#include "pch.h"

#include "singleinstance/InstanceChannel.h"

#include "Logging.h"
#include "Util.h"
#include "streams/StreamTransit.h"

#ifdef _WIN32
#include <sddl.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace {

// 回执只表示已接收，一字节即足
constexpr char kAckByte = 'A';

QString currentUserId() {
#ifdef _WIN32
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return QString();
    QString out;
    DWORD size = 0;
    if (GetTokenInformation(token, TokenUser, nullptr, 0, &size) ||
        GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        std::vector<BYTE> buf(size);
        if (GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
            const auto *user = reinterpret_cast<const TOKEN_USER *>(buf.data());
            wchar_t *sid = nullptr;
            if (ConvertSidToStringSidW(user->User.Sid, &sid)) {
                out = QString::fromWCharArray(sid);
                LocalFree(sid);
            }
        }
    }
    CloseHandle(token);
    return out;
#else
    return QString::number(::getuid());
#endif
}

// 取 core 模块自身路径；AppImage 用 $APPIMAGE 指向的文件本体——内部挂载路径
// 每次启动都不同，哈希会永不命中。
QString normalizedCoreModulePath() {
    QString path;
#ifdef _WIN32
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&normalizedCoreModulePath), &module) ||
        !module) {
        return QString();
    }
    std::wstring buf(MAX_PATH, L'\0');
    DWORD len = 0;
    while ((len = GetModuleFileNameW(module, buf.data(), DWORD(buf.size()))) == buf.size())
        buf.resize(buf.size() * 2); // 截断即按原长返回，扩容重取
    if (len == 0)
        return QString();
    buf.resize(len);
    // 展开失败退回原串：要防的是同一文件两种拼写分出两个域，不是拒绝启动
    std::wstring longBuf(buf.size() + MAX_PATH, L'\0');
    const DWORD longLen = GetLongPathNameW(buf.c_str(), longBuf.data(), DWORD(longBuf.size()));
    if (longLen > 0 && longLen < longBuf.size())
        path = QString::fromWCharArray(longBuf.data(), longLen);
    else
        path = QString::fromWCharArray(buf.data(), buf.size());
#else
    if (const QString appImage = qEnvironmentVariable("APPIMAGE"); !appImage.isEmpty()) {
        path = appImage;
    } else {
        Dl_info info{};
        if (dladdr(reinterpret_cast<void *>(&normalizedCoreModulePath), &info) && info.dli_fname) {
            path = QString::fromLocal8Bit(info.dli_fname);
            // dladdr 可能返回裸名（$ORIGIN 同位加载），按可执行目录解析回绝对
            if (QFileInfo(path).isRelative())
                path = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(path);
        }
    }
#endif
    if (path.isEmpty())
        return QString();
    path = QDir::cleanPath(path);
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    path = path.toLower();
#endif
    return path;
}

// 公共通道载荷不可信：只收入口定形串（绝对路径或含 "://"），相对串不按本进程 CWD
// 猜目标；stdin 标记与转接串一律丢弃（转接串会绕过提供者端点与凭据）
QStringList sanitizeIncomingFiles(const QStringList &files) {
    QStringList out;
    out.reserve(files.size());
    for (const QString &raw : files) {
        if (raw.isEmpty() || Util::Url::isMpvStdin(raw) || StreamTransit::isTransitUri(raw))
            continue;
        // 相对串先拒，不交给 toIdentity 按接收端 CWD 绝对化
        if (!Util::Url::isDefiniteForm(raw))
            continue;
        const QString entry = Util::Url::toNative(Util::Url::toIdentity(raw));
        // 畸形 file: 串折不出本地路径时为空
        if (!entry.isEmpty())
            out.append(entry);
    }
    return out;
}

// 端点不存在 / 连接被拒才确认无监听者；其余失败无法确认端点已陈旧，不得清理
InstanceChannel::ForwardResult classifyConnectFailure(const QLocalSocket &socket) {
    const QLocalSocket::LocalSocketError err = socket.error();
    if (err == QLocalSocket::ServerNotFoundError || err == QLocalSocket::ConnectionRefusedError)
        return InstanceChannel::ForwardResult::NoListener;
    return InstanceChannel::ForwardResult::Unreachable;
}

} // namespace

QString InstanceChannel::channelName() {
    static const QString cached = [] {
        const QString corePath = normalizedCoreModulePath();
        const QString userId = currentUserId();
        if (corePath.isEmpty() || userId.isEmpty())
            return QString();
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(userId.toUtf8());
        hash.addData(corePath.toUtf8());
        // 不用 qHash：它带每进程随机种子，跨进程命名会失配
        return QStringLiteral("oxbow-si-") + QString::fromLatin1(hash.result().left(16).toHex());
    }();
    return cached;
}

void InstanceChannel::removeStaleEndpoint() {
    const QString name = channelName();
    if (!name.isEmpty())
        QLocalServer::removeServer(name);
}

QStringList InstanceChannel::resolveForwardPaths(const QStringList &files) {
    QStringList out;
    out.reserve(files.size());
    for (const QString &file : files) {
        if (file.isEmpty() || Util::Url::isMpvStdin(file) || Util::Url::isNetworkStream(file) ||
            file.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive) ||
            QFileInfo(file).isAbsolute()) {
            out.append(file);
        } else {
            out.append(Util::Url::toIdentity(file));
        }
    }
    return out;
}

InstanceChannel::ForwardResult InstanceChannel::forward(const QStringList &files) {
    const QString name = channelName();
    if (name.isEmpty())
        return ForwardResult::Unreachable; // 无通道可清理，直接回退

    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(kConnectTimeoutMs))
        return classifyConnectFailure(socket);

    QJsonObject request;
    request.insert(QStringLiteral("files"), QJsonArray::fromStringList(files));
    const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    if (socket.write(payload) != payload.size() || !socket.waitForBytesWritten(kAckTimeoutMs))
        return ForwardResult::Failed;

    QDeadlineTimer deadline(kAckTimeoutMs);
    while (true) {
        const qint64 remaining = deadline.remainingTime();
        if (remaining <= 0 || !socket.waitForReadyRead(int(remaining)))
            return ForwardResult::Failed;
        if (!socket.read(1).isEmpty()) {
#ifdef _WIN32
            // 主实例没有置前权，不让权则恢复激活退化为任务栏闪烁
            AllowSetForegroundWindow(ASFW_ANY);
#endif
            return ForwardResult::Acked;
        }
    }
}

InstanceChannel::ForwardResult InstanceChannel::probeListener() {
    const QString name = channelName();
    if (name.isEmpty())
        return ForwardResult::Unreachable;
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(kConnectTimeoutMs))
        return classifyConnectFailure(socket);
    socket.disconnectFromServer();
    return ForwardResult::Acked;
}

InstanceChannel::InstanceChannel(MultiOpen::Mode initialMode, QObject *parent)
    : QObject(parent), m_mode(initialMode) {}

bool InstanceChannel::startListening() {
    if (m_server && m_server->isListening())
        return true;
    const QString name = channelName();
    if (name.isEmpty())
        return false;
    if (!m_server) {
        m_server = new QLocalServer(this);
        connect(m_server, &QLocalServer::newConnection, this, &InstanceChannel::onNewConnection);
    }
    if (!m_server->listen(name)) {
        return false;
    }
    return true;
}

void InstanceChannel::stopListening() {
    if (m_server)
        m_server->close();
}

bool InstanceChannel::isListening() const { return m_server && m_server->isListening(); }

void InstanceChannel::applyMode(MultiOpen::Mode newMode) {
    m_mode = newMode;
    if (!MultiOpen::participatesInIpc(newMode)) {
        stopListening();
        return;
    }
    if (isListening())
        return; // 两个 IPC 档之间切换只更新处理模式
    // 监听失败静默保持未监听：已有实例监听、权限或安全软件拦截都不报错、不退出
    if (startListening())
        return;
    if (probeListener() == ForwardResult::NoListener) {
        removeStaleEndpoint();
        startListening();
    }
}

void InstanceChannel::releaseGate() {
    m_gateReleased = true;
    pump();
}

void InstanceChannel::finishRequest() {
    if (!m_inFlight)
        return;
    m_inFlight = false;
    m_deferred = false;
    m_queue.removeFirst();
    pump();
}

void InstanceChannel::deferRequest() {
    if (!m_inFlight)
        return;
    m_deferred = true; // 队首保留，由 resumeDeferred 重投同一条
}

void InstanceChannel::resumeDeferred() {
    if (!m_inFlight || !m_deferred)
        return;
    m_deferred = false;
    const Pending &head = m_queue.first();
    emit requestReady(head.files, head.mode);
}

void InstanceChannel::onNewConnection() {
    while (m_server && m_server->hasPendingConnections()) {
        QLocalSocket *socket = m_server->nextPendingConnection();
        m_inbox.insert(socket, QByteArray());
        connect(socket, &QLocalSocket::readyRead, this, &InstanceChannel::onSocketReadyRead);
        connect(socket, &QLocalSocket::disconnected, this, &InstanceChannel::onSocketDisconnected);
        // 对端可能在信号接好前已写入，补拉一次
        if (socket->bytesAvailable() > 0)
            onSocketReadyRead();
    }
}

void InstanceChannel::onSocketReadyRead() {
    auto *socket = qobject_cast<QLocalSocket *>(sender());
    if (!socket)
        return;
    const QByteArray chunk = socket->readAll();
    m_inbox[socket].append(chunk);
    const qsizetype nl = m_inbox[socket].indexOf('\n');
    if (nl < 0)
        return;
    const QByteArray line = m_inbox[socket].left(nl);
    m_inbox[socket].clear();
    // 先回执再入队：确认只表示已接收，执行排在门控之后
    socket->write(&kAckByte, 1);
    socket->flush();
    socket->disconnectFromServer();

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        OXBOW_LOG_DEBUG() << "instance channel: malformed request dropped";
        return;
    }
    QStringList files;
    const QJsonValue value = doc.object().value(QStringLiteral("files"));
    if (value.isArray()) {
        const QJsonArray array = value.toArray();
        files.reserve(array.size());
        for (const QJsonValue &item : array)
            files.append(item.toString());
    }
    enqueueRequest(files);
}

void InstanceChannel::onSocketDisconnected() {
    auto *socket = qobject_cast<QLocalSocket *>(sender());
    if (!socket)
        return;
    m_inbox.remove(socket);
    socket->deleteLater();
}

void InstanceChannel::enqueueRequest(const QStringList &files) {
    // 快照模式，使切档不影响已入队请求；入队前统一整形（转发与本地提交同一入口）
    m_queue.append(Pending{sanitizeIncomingFiles(files), m_mode});
    pump();
}

void InstanceChannel::submitLocalRequest(const QStringList &files) { enqueueRequest(files); }

void InstanceChannel::pump() {
    if (!m_gateReleased || m_inFlight || m_queue.isEmpty())
        return;
    m_inFlight = true;
    const Pending &head = m_queue.first();
    emit requestReady(head.files, head.mode);
}
