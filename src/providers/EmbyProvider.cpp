#include "pch.h"

#include "EmbyProvider.h"

#include "Constants.h"
#include "ProviderSettingsPage.h"
#include "ServiceRegistry.h"
#include "Util.h"
#include "Version.h"
#include "entities/EmbyEntity.h"
#include "playbackreport/PlaybackReporter.h"
#include "streams/HttpByteStream.h"
#include "streams/StreamEndpoint.h"
#include "ui/ExtensionFilterEdit.h"

namespace {
QString trText(const char *source) { return QCoreApplication::translate("EmbyProvider", source); }

// 根枚举要 userId、身份与报告者认领要 serverId、授权要 token，三项缺一即不可用
bool credentialsComplete(const QString &serverId, const QString &token, const QString &userId) {
    return !serverId.isEmpty() && !token.isEmpty() && !userId.isEmpty();
}

// 授权头是带引号的逗号分隔键值，主机名含引号、反斜杠、非 ASCII 或为空都会破坏头语法
QString deviceName() {
    static const QString name = [] {
        const QString host = QSysInfo::machineHostName();
        const bool clean =
            !host.isEmpty() && !host.contains(QLatin1Char('"')) &&
            !host.contains(QLatin1Char('\\')) &&
            std::all_of(host.cbegin(), host.cend(), [](QChar c) { return c.unicode() < 0x80; });
        if (clean)
            return host;
        const QString os = QSysInfo::prettyProductName();
        return os.isEmpty() ? App::name() : os;
    }();
    return name;
}

// Path 是原始文件名与原始后缀的唯一可靠来源
constexpr char kItemFields[] = "MediaSources,DateCreated,PremiereDate,Path";

// 服务器路径分隔符随其操作系统而异，'/' 与 '\' 都作边界
QString extractFileName(const QString &path) {
    if (path.isEmpty())
        return {};
    const qsizetype sep =
        qMax(path.lastIndexOf(QLatin1Char('/')), path.lastIndexOf(QLatin1Char('\\')));
    return sep >= 0 ? path.mid(sep + 1) : path;
}

// 字段缺位用 isValid() 判：直接 toLongLong 会把 JSON null 落成 0，显示成第 0 季 / 第 0 集
QString episodeDisplayName(const QString &type, const QString &name, const QJsonObject &obj) {
    if (type != QLatin1String("episode") || name.isEmpty())
        return name;
    const QVariant season = obj.value(QLatin1String("ParentIndexNumber")).toVariant();
    const QVariant episode = obj.value(QLatin1String("IndexNumber")).toVariant();
    if (!episode.isValid())
        return name;
    const auto padded = [](const QVariant &v) {
        return QString::number(v.toLongLong()).rightJustified(2, QLatin1Char('0'));
    };
    if (!season.isValid())
        return QStringLiteral("E%1 - %2").arg(padded(episode), name);
    return QStringLiteral("S%1E%2 - %3").arg(padded(season), padded(episode), name);
}

QString performerOf(const QJsonObject &obj) {
    QStringList names;
    const QJsonArray arr = obj.value(QLatin1String("Artists")).toArray();
    for (const QJsonValue &value : arr) {
        const QString artist = value.toString();
        if (!artist.isEmpty())
            names << artist;
    }
    if (!names.isEmpty())
        return names.join(QLatin1String("; "));
    return obj.value(QLatin1String("AlbumArtist")).toString();
}

// 服务器把缺失日期序列化为 0001-01-01，解析成功也视作缺位
QDateTime parseIsoDate(const QString &text) {
    if (text.isEmpty())
        return {};
    const QDateTime dt = QDateTime::fromString(text, Qt::ISODate);
    if (!dt.isValid() || dt.date().year() <= 1)
        return {};
    return dt;
}

std::expected<QJsonArray, QString> parseItemsResponse(const QByteArray &body) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return std::unexpected(
            trText(QT_TRANSLATE_NOOP("EmbyProvider", "Invalid JSON response from server.")));
    const QJsonArray items = doc.object().value(QLatin1String("Items")).toArray();
    if (items.isEmpty() && !doc.object().contains(QLatin1String("Items")))
        return std::unexpected(
            trText(QT_TRANSLATE_NOOP("EmbyProvider", "Invalid JSON response from server.")));
    return items;
}

QString apiRequestError(const HttpClient::Response &resp) {
    if (resp.canceled)
        return trText(QT_TRANSLATE_NOOP("EmbyProvider", "Request canceled."));
    if (!resp.error.isEmpty())
        return trText(QT_TRANSLATE_NOOP("EmbyProvider", "Network error: %1")).arg(resp.error);
    return trText(QT_TRANSLATE_NOOP("EmbyProvider", "Server returned HTTP %1.")).arg(resp.status);
}

// MediaBrowser 授权头；token 只进请求头，不进 URL、实体与配置
QByteArray authorizationHeaderValue(const QString &token) {
    QString auth = QStringLiteral("MediaBrowser Client=\"%1\", Device=\"%2\", DeviceId=\"%2\", "
                                  "Version=\"%3\"")
                       .arg(App::name(), deviceName(), App::versionInfo());
    if (!token.isEmpty())
        auth += QStringLiteral(", Token=\"%1\"").arg(token);
    return auth.toUtf8();
}

// 名字与成员 makeApiRequest 刻意错开：类作用域名字查找会遮蔽同名自由函数
HttpClient::Request assembleApiRequest(const QString &baseUrl, const QString &token,
                                       const QString &path, const QByteArray &method,
                                       const QByteArray &body = {}) {
    HttpClient::Request req;
    req.url = QUrl(baseUrl + path, QUrl::ParsingMode::TolerantMode);
    req.method = method;
    req.body = body;
    if (!body.isEmpty())
        req.contentType = QByteArrayLiteral("application/json");
    req.headers.append({QByteArrayLiteral("Authorization"), authorizationHeaderValue(token)});
    // Emby 忽略 Accept 的 CamelCase profile，恒返回 PascalCase
    req.headers.append({QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json")});
    return req;
}

// error 非空即失败；error 与各凭据字段皆空即取消
struct EmbyAuthResult {
    QString serverId;
    QString accessToken;
    QString userId;
    QString error;
};

// 取消后响应字段无意义，调用方须先查 cancel 再查 error
HttpClient::Response execCancelable(const HttpClient &client, const HttpClient::Request &req,
                                    const std::atomic_bool &cancel) {
    const auto id = client.submit(req);
    while (!HttpClient::wait(id, 100)) {
        if (cancel) {
            HttpClient::abort(id);
            break;
        }
    }
    return HttpClient::take(id);
}

// 拆出 <type, itemId>；serverId 须与本实例一致
std::expected<std::pair<QString, QString>, QString> parseEmbyUrn(const QString &identity,
                                                                 const QString &serverId) {
    const QString scheme = QString::fromLatin1(kEmbyScheme);
    if (!identity.startsWith(scheme))
        return std::unexpected(QStringLiteral("identity is not an Emby URN"));
    const QStringList segs = identity.mid(scheme.size()).split(QLatin1Char('/'));
    if (segs.size() != 3 || segs.at(0) != serverId || segs.at(1).isEmpty() || segs.at(2).isEmpty())
        return std::unexpected(QStringLiteral("malformed Emby identity"));
    return std::make_pair(segs.at(1), segs.at(2));
}

// 取流走 /Items/{id}/Download；Range / 206 / seek 由 HttpByteStream 承担。
// 构造后不可变、任意线程可析构
class EmbyStreamEndpoint final : public StreamEndpoint {
  public:
    EmbyStreamEndpoint(QString serverUrl, QString serverId, QString token,
                       std::shared_ptr<ServiceRegistry> registry)
        : m_serverUrl(std::move(serverUrl)), m_serverId(std::move(serverId)),
          m_token(std::move(token)), m_registry(std::move(registry)) {}

    std::expected<std::shared_ptr<ByteStream>, QString>
    openStream(const QString &identity) const override {
        // serverId 不一致属编程错误：不静默错播另一台服务器的内容
        const auto urn = parseEmbyUrn(identity, m_serverId);
        if (!urn)
            return std::unexpected(urn.error());

        const auto client = m_registry ? m_registry->resolve<HttpClient>() : nullptr;
        if (!client)
            return std::unexpected(QStringLiteral("http client unavailable"));

        HttpStreamTarget target;
        target.url = m_serverUrl + QStringLiteral("/Items/%1/Download").arg(urn->second);
        // headers 是 QString 对，授权头恒 ASCII
        target.headers.append({QStringLiteral("Authorization"),
                               QString::fromUtf8(authorizationHeaderValue(m_token))});
        auto opened = HttpByteStream::open(HttpByteStream::makeFeed(client), target);
        if (!opened)
            return std::unexpected(opened.error());
        return opened.value();
    }

  private:
    QString m_serverUrl;
    QString m_serverId;
    QString m_token;
    std::shared_ptr<ServiceRegistry> m_registry;
};

// 寿命归提供者、无环；认领要已登录且 URN 的 serverId 一致。认证类（401 / 403）
// 连续 3 次永久停手，重新授权换实例才解除
class EmbyReporter final : public PlaybackReporter {
  public:
    EmbyReporter(QString serverUrl, QString serverId, QString token, QString userId,
                 std::shared_ptr<ServiceRegistry> registry)
        : m_serverUrl(std::move(serverUrl)), m_serverId(std::move(serverId)),
          m_token(std::move(token)), m_userId(std::move(userId)), m_registry(std::move(registry)) {}

    void playbackEvent(const PlaybackEvent &ev) override {
        if (m_fused)
            return;
        if (!credentialsComplete(m_serverId, m_token, m_userId))
            return;
        const auto urn = parseEmbyUrn(ev.identity, m_serverId);
        if (!urn)
            return;

        // 换段只在 Start 复位；别的阶段换段属陈旧会话尾巴，忽略
        if (ev.sessionToken != m_sessionToken) {
            if (ev.phase != PlaybackEvent::Phase::Start)
                return;
            m_sessionToken = ev.sessionToken;
            m_lastReported = ev.positionSeconds;
            m_lastPaused = ev.paused;
            postPlaying(QStringLiteral("/Sessions/Playing"), ev, urn->second);
            return;
        }

        switch (ev.phase) {
        case PlaybackEvent::Phase::Start: // 重复 Start：重发幂等，基线照刷
            m_lastReported = ev.positionSeconds;
            m_lastPaused = ev.paused;
            postPlaying(QStringLiteral("/Sessions/Playing"), ev, urn->second);
            break;
        case PlaybackEvent::Phase::Progress: {
            // 按位置差隔节流而非采样次数：暂停期位置不动自然停发，服务器据此不再计时
            const bool pauseSwitched = m_lastPaused != ev.paused;
            const double diff = ev.positionSeconds - m_lastReported;
            if (!pauseSwitched && diff < 10.0 && diff > -5.0)
                return;
            m_lastReported = ev.positionSeconds;
            m_lastPaused = ev.paused;
            postPlaying(QStringLiteral("/Sessions/Playing/Progress"), ev, urn->second);
            break;
        }
        case PlaybackEvent::Phase::Stop:
            m_sessionToken.clear();
            postPlaying(QStringLiteral("/Sessions/Playing/Stopped"), ev, urn->second);
            break;
        }
    }

  private:
    // 三端点共用最小字段集；服务器按位置 ≈ duration 自行判已看
    void postPlaying(const QString &path, const PlaybackEvent &ev, const QString &itemId) {
        // 上报面缺 client 静默即可，只有枚举 / 取流需要显影装配失败
        const auto client = m_registry ? m_registry->resolve<HttpClient>() : nullptr;
        if (!client)
            return;
        QJsonObject body;
        body.insert(QLatin1String("ItemId"), itemId);
        body.insert(QLatin1String("PositionTicks"),
                    static_cast<qint64>(qMax(0.0, ev.positionSeconds) * 1e7));
        body.insert(QLatin1String("IsPaused"), ev.paused);
        body.insert(QLatin1String("PlaySessionId"), ev.sessionToken);
        body.insert(QLatin1String("PlayMethod"), QStringLiteral("DirectPlay"));
        const HttpClient::Request req =
            assembleApiRequest(m_serverUrl, m_token, path, QByteArrayLiteral("POST"),
                               QJsonDocument(body).toJson(QJsonDocument::Compact));
        // 恒至多一条在途：wait(1000) 未完即 abort，改节流或切片须重算
        const auto id = client->submit(req);
        if (!HttpClient::wait(id, 1000))
            HttpClient::abort(id);
        const HttpClient::Response res = HttpClient::take(id);
        // 只认认证类（401 / 403）连续 3 次停手，2xx 清零；其余计数不清零
        // （400 / 404 / 5xx / status 0 均非认证失效）
        if (res.status >= 200 && res.status < 300) {
            m_authFailures = 0;
            return;
        }
        if (res.status == 401 || res.status == 403) {
            if (++m_authFailures >= 3)
                m_fused = true;
        }
    }

    QString m_serverUrl;
    QString m_serverId;
    QString m_token;
    QString m_userId;
    std::shared_ptr<ServiceRegistry> m_registry;
    QString m_sessionToken;
    double m_lastReported = 0;
    bool m_lastPaused = false;
    // 退避不随会话复位：token 失效常驻，重新授权换实例才解除
    int m_authFailures = 0;
    bool m_fused = false;
};

// ok 决定消息框图标：成功 information、失败 warning
struct EmbyTestOutcome {
    bool ok = false;
    QString message;
};
} // namespace

EmbyProvider::EmbyProvider(const QString &serverUrl, const QString &serverId, const QString &token,
                           const QString &userId, const QStringList &extensions,
                           const std::shared_ptr<ServiceRegistry> &registry)
    : PlaylistProvider(registry), m_serverUrl(serverUrl), m_serverId(serverId), m_token(token),
      m_userId(userId), m_extensions(extensions) {
    // 只造实例不注册：注册点在列表绑定点（投递路由需要列表身份）
    setReporter(std::make_shared<EmbyReporter>(serverUrl, serverId, token, userId, registry));
}

QString EmbyProvider::typeKey() const { return QLatin1String(kEmbyProviderKey); }

bool EmbyProvider::supportsModify() const { return false; }
bool EmbyProvider::supportsSort() const { return true; }

QString EmbyProvider::displayName() { return trText(kEmbyProviderName); }

QString EmbyProvider::normalizeServerUrl(const QString &text) {
    QString s = text.trimmed();
    if (s.isEmpty())
        return s;
    if (!s.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !s.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))
        s.prepend(QLatin1String("http://"));
    while (s.endsWith(QLatin1Char('/')))
        s.chop(1);
    return s;
}

std::optional<QString> EmbyProvider::validateInput(const QString &rawUrl) {
    const QString url = normalizeServerUrl(rawUrl);
    if (url.isEmpty())
        return trText(QT_TRANSLATE_NOOP("EmbyProvider", "Enter the server URL."));
    const QUrl parsed = QUrl(url, QUrl::ParsingMode::TolerantMode);
    if (!parsed.isValid() || parsed.host().isEmpty())
        return trText(QT_TRANSLATE_NOOP("EmbyProvider", "Invalid server URL: %1")).arg(url);
    // user:pass@ 会随 embyUrl 落盘，与不保存用户名和密码相悖
    if (!parsed.userInfo().isEmpty())
        return trText(QT_TRANSLATE_NOOP("EmbyProvider",
                                        "Enter the server URL without a user name or password."));
    return std::nullopt;
}

HttpClient::Request EmbyProvider::makeApiRequest(const QString &path) const {
    return assembleApiRequest(m_serverUrl, m_token, path, QByteArrayLiteral("GET"));
}

// 恒转接：mpv 侧的播放串不得携带凭据，directPlayUrl 永不启用
PlaylistProvider::TransitCapability EmbyProvider::transitCapability() const {
    return TransitCapability::Required;
}

std::shared_ptr<StreamEndpoint> EmbyProvider::createStreamEndpoint() const {
    return std::make_shared<EmbyStreamEndpoint>(m_serverUrl, m_serverId, m_token, registry());
}

std::expected<PlaylistProvider::Enumeration, QString>
EmbyProvider::enumerate(const QStringList &parent) const {
    const std::shared_ptr<HttpClient> client =
        registry() ? registry()->resolve<HttpClient>() : nullptr;
    if (!client) {
        Q_ASSERT(false);
        return std::unexpected(
            trText(QT_TRANSLATE_NOOP("EmbyProvider", "HTTP client is not available.")));
    }
    // 未登录整次失败给明确文案，不静默返回空层
    if (!credentialsComplete(m_serverId, m_token, m_userId))
        return std::unexpected(
            trText(QT_TRANSLATE_NOOP("EmbyProvider", "Not signed in to the Emby server.")));

    // 媒体库列表走 /Users/{id}/Views（Emby 无 /UserViews）
    const QString path = parent.isEmpty() ? QStringLiteral("/Users/%1/Views").arg(m_userId)
                                          : QStringLiteral("/Items?parentId=%1&fields=%2")
                                                .arg(parent.last(), QLatin1String(kItemFields));
    const HttpClient::Request req = makeApiRequest(path);
    const HttpClient::Response resp = client->exec(req);
    const bool ok = resp.status == 200 && !resp.canceled && resp.error.isEmpty();
    if (!ok)
        return std::unexpected(apiRequestError(resp));
    const auto items = parseItemsResponse(resp.body);
    if (!items)
        return std::unexpected(items.error());

    Enumeration out;
    for (const QJsonValue &value : *items) {
        const QJsonObject obj = value.toObject();
        const QString id = obj.value(QLatin1String("Id")).toString();
        if (id.isEmpty())
            continue;
        const QString name = obj.value(QLatin1String("Name")).toString();

        // 可播与否交给扩展名清单；IsFolder 是基础字段，默认返回
        const bool isFolder = obj.value(QLatin1String("IsFolder")).toBool();
        if (parent.isEmpty() || isFolder) {
            // path 留空：Emby 无自然路径形态
            Container container;
            container.id = id;
            container.title = name.isEmpty() ? id : name;
            out.containers.push_back(std::move(container));
            continue;
        }

        // 后缀过滤按原始路径字面比对
        const QJsonArray sources = obj.value(QLatin1String("MediaSources")).toArray();
        QString rawPath = obj.value(QLatin1String("Path")).toString();
        if (rawPath.isEmpty() && !sources.isEmpty())
            rawPath = sources.at(0).toObject().value(QLatin1String("Path")).toString();
        const QString rawName = extractFileName(rawPath);

        if (!Util::passesExtensionFilter(rawPath, m_extensions))
            continue;

        // 空类型落 unknown（起流期报错）。直构实体不经工厂：枚举侧绕过工厂分派无损
        const QString type = obj.value(QLatin1String("Type")).toString().toLower();
        const QString urn = QStringLiteral("%1%2/%3/%4")
                                .arg(QLatin1String(kEmbyScheme), m_serverId,
                                     type.isEmpty() ? QStringLiteral("unknown") : type, id);
        auto entity = std::make_shared<EmbyEntity>(urn, registry());
        // 显示名可带集号前缀，文件名取原始路径末段；空则不注
        const QString displayName = episodeDisplayName(type, name, obj);
        if (!displayName.isEmpty())
            injectDisplayName(*entity, displayName);
        if (!rawName.isEmpty())
            injectFileName(*entity, rawName);

        const QDateTime created = parseIsoDate(obj.value(QLatin1String("DateCreated")).toString());
        if (!sources.isEmpty() || created.isValid()) {
            FileMeta fm;
            // Size 键存在但值为 0 不作实值：未刮削音乐条目会把未知显示成 0 字节
            const QVariant size =
                sources.isEmpty()
                    ? QVariant()
                    : sources.at(0).toObject().value(QLatin1String("Size")).toVariant();
            if (size.isValid() && size.toLongLong() > 0)
                fm.size = size.toLongLong();
            if (created.isValid())
                fm.created = created;
            injectFileMeta(*entity, fm);
        }
        // title 用服务端标题原样（集号前缀只属列表显示名）；format 空回退 MediaSources[0].Container
        const qint64 runTimeTicks =
            obj.value(QLatin1String("RunTimeTicks")).toVariant().toLongLong();
        const QDateTime premiered =
            parseIsoDate(obj.value(QLatin1String("PremiereDate")).toString());
        QString format = obj.value(QLatin1String("Container")).toString();
        if (format.isEmpty() && !sources.isEmpty())
            format = sources.at(0).toObject().value(QLatin1String("Container")).toString();
        const QString album = obj.value(QLatin1String("Album")).toString();
        const QString performer = performerOf(obj);
        if (runTimeTicks > 0 || premiered.isValid() || !format.isEmpty() || !name.isEmpty() ||
            !album.isEmpty() || !performer.isEmpty()) {
            PlaylistEntity::MediaMeta mm;
            if (runTimeTicks > 0)
                mm.duration = runTimeTicks / 10000000.0;
            if (premiered.isValid())
                mm.recordedDate = premiered;
            if (!format.isEmpty())
                mm.format = format;
            if (!name.isEmpty())
                mm.title = name;
            if (!album.isEmpty())
                mm.album = album;
            if (!performer.isEmpty())
                mm.performer = performer;
            injectMediaMeta(*entity, mm);
        }
        out.entities.push_back(std::move(entity));
    }
    return out;
}

void EmbyProvider::saveSettings(QSettings &settings) const {
    writeProviderKey(settings);
    settings.setValue(QStringLiteral("embyUrl"), m_serverUrl);
    settings.setValue(QStringLiteral("embyServerId"), m_serverId);
    settings.setValue(QStringLiteral("embyToken"), m_token); // 明文落 INI，与既有配置一致
    settings.setValue(QStringLiteral("embyUserId"), m_userId);
    settings.setValue(QStringLiteral("embyExtensions"), m_extensions);
    settings.setValue(QStringLiteral("sortKey"), int(sortRule().key));
    settings.setValue(QStringLiteral("sortAscending"), sortRule().ascending);
}

std::shared_ptr<PlaylistProvider>
EmbyProvider::load(QSettings &settings, const std::shared_ptr<ServiceRegistry> &registry) {
    auto provider = std::make_shared<EmbyProvider>(
        settings.value(QStringLiteral("embyUrl")).toString(),
        settings.value(QStringLiteral("embyServerId")).toString(),
        settings.value(QStringLiteral("embyToken")).toString(),
        settings.value(QStringLiteral("embyUserId")).toString(),
        settings.value(QStringLiteral("embyExtensions")).toStringList(), registry);
    const SortRule rule{static_cast<SortKey>(settings.value(QStringLiteral("sortKey"), 0).toInt()),
                        settings.value(QStringLiteral("sortAscending"), true).toBool()};
    provider->setSortRule(rule);
    return provider;
}

// 模态登录框：请求在任务线程发出、结果经 QFutureWatcher 回 GUI；取消旗为共享原子，
// 对话框销毁后工作线程仍可安全读取
class EmbySignInDialog : public QDialog {
    Q_OBJECT
  public:
    EmbySignInDialog(const QString &serverUrl, const std::shared_ptr<ServiceRegistry> &registry,
                     QWidget *parent)
        : QDialog(parent), m_serverUrl(serverUrl), m_registry(registry) {
        setWindowTitle(tr("Sign In to Emby"));
        setModal(true);
        setMinimumWidth(320);

        auto *layout = new QVBoxLayout(this);
        auto *form = new QFormLayout;
        m_userEdit = new QLineEdit;
        m_passEdit = new QLineEdit;
        m_passEdit->setEchoMode(QLineEdit::Password);
        form->addRow(tr("Username"), m_userEdit);
        form->addRow(tr("Password"), m_passEdit);
        layout->addLayout(form);

        m_statusLabel = new QLabel;
        m_statusLabel->setWordWrap(true);
        layout->addWidget(m_statusLabel);

        layout->addStretch(1);

        auto *buttonRow = new QHBoxLayout;
        buttonRow->addStretch(1);
        m_signInButton = new QPushButton(tr("Sign In"));
        m_signInButton->setDefault(true);
        buttonRow->addWidget(m_signInButton);
        auto *cancelButton = new QPushButton(tr("Cancel"));
        buttonRow->addWidget(cancelButton);
        buttonRow->addStretch(1);
        layout->addLayout(buttonRow);

        connect(m_signInButton, &QPushButton::clicked, this, &EmbySignInDialog::submit);
        connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
        m_userEdit->setFocus();
    }

    // accessToken 为空 = 未完成授权
    const EmbyAuthResult &result() const { return m_result; }

  protected:
    void reject() override {
        if (m_cancel)
            *m_cancel = true;
        QDialog::reject();
    }

  private:
    void submit() {
        if (m_inFlight)
            return; // 按钮已禁用，这里再兜一道
        const QString user = m_userEdit->text().trimmed();
        if (user.isEmpty()) {
            m_statusLabel->setText(tr("Enter the user name."));
            m_userEdit->setFocus();
            return;
        }
        const QString password = m_passEdit->text(); // Emby 允许无密码用户
        m_statusLabel->clear();
        m_inFlight = true;
        m_signInButton->setEnabled(false);
        const quint64 serial = ++m_requestSerial;
        auto cancel = std::make_shared<std::atomic_bool>(false);
        m_cancel = cancel;
        auto watcher = new QFutureWatcher<EmbyAuthResult>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, serial, cancel] {
            watcher->deleteLater();
            const EmbyAuthResult r = watcher->result();
            if (serial != m_requestSerial)
                return; // 陈旧结果不回填
            *cancel = true;
            m_cancel.reset();
            m_inFlight = false;
            if (!isVisible())
                return;
            m_signInButton->setEnabled(true);
            if (!r.error.isEmpty()) {
                m_statusLabel->setText(r.error);
                return;
            }
            if (r.accessToken.isEmpty())
                return;
            m_result = r;
            accept();
        });
        const QString serverUrl = m_serverUrl;
        const auto registry = m_registry;
        watcher->setFuture(QtConcurrent::run([serverUrl, registry, cancel, user,
                                              password]() -> EmbyAuthResult {
            EmbyAuthResult out;
            const auto client = registry ? registry->resolve<HttpClient>() : nullptr;
            if (!client) {
                out.error =
                    trText(QT_TRANSLATE_NOOP("EmbyProvider", "HTTP client is not available."));
                return out;
            }
            const QJsonObject bodyObj{{QLatin1String("Username"), user},
                                      {QLatin1String("Pw"), password}};
            const QByteArray body = QJsonDocument(bodyObj).toJson(QJsonDocument::Compact);
            const HttpClient::Response resp = execCancelable(
                *client,
                assembleApiRequest(serverUrl, {}, QStringLiteral("/Users/AuthenticateByName"),
                                   QByteArrayLiteral("POST"), body),
                *cancel);
            if (*cancel)
                return EmbyAuthResult{}; // 取消：error 恒空
            if (resp.status == 401) {
                out.error =
                    trText(QT_TRANSLATE_NOOP("EmbyProvider", "Invalid username or password."));
                return out;
            }
            if (resp.status != 200 || !resp.error.isEmpty()) {
                out.error = apiRequestError(resp);
                return out;
            }
            const QJsonObject obj = QJsonDocument::fromJson(resp.body).object();
            out.accessToken = obj.value(QLatin1String("AccessToken")).toString();
            out.serverId = obj.value(QLatin1String("ServerId")).toString();
            out.userId =
                obj.value(QLatin1String("User")).toObject().value(QLatin1String("Id")).toString();
            if (out.accessToken.isEmpty() || out.serverId.isEmpty() || out.userId.isEmpty()) {
                out.error =
                    trText(QT_TRANSLATE_NOOP("EmbyProvider", "Invalid JSON response from server."));
                return out;
            }
            return out;
        }));
    }

    QString m_serverUrl;
    std::shared_ptr<ServiceRegistry> m_registry;
    QLineEdit *m_userEdit = nullptr;
    QLineEdit *m_passEdit = nullptr;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_signInButton = nullptr;
    EmbyAuthResult m_result;
    std::shared_ptr<std::atomic_bool> m_cancel; // 共享取消旗：对话框销毁后任务自行收尾
    quint64 m_requestSerial = 0;
    bool m_inFlight = false;
};

// 登录状态静态判定、不做连通性验证；登录产物先落页面，accept 期经 build 才落盘
class EmbySettingsPage : public ProviderSettingsPage {
    Q_OBJECT
  public:
    EmbySettingsPage(const EmbyProvider *seed, const std::shared_ptr<ServiceRegistry> &registry,
                     QWidget *parent)
        : ProviderSettingsPage(parent), m_seed(seed), m_registry(registry) {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *form = new QFormLayout;
        form->setContentsMargins(0, 0, 0, 0);

        m_urlEdit = new QLineEdit;
        form->addRow(tr("URL"), m_urlEdit);

        m_statusLabel = new QLabel;
        form->addRow(QString(), m_statusLabel);
        m_authButton = new QPushButton;
        form->addRow(QString(), m_authButton);
        m_testButton = new QPushButton(tr("Test"));
        form->addRow(QString(), m_testButton);

        m_extFilter = new ExtensionFilterEdit;
        form->addRow(tr("Filter"), m_extFilter);
        auto *extNote =
            new QLabel(tr("Space-separated file extensions; leave empty for no filter"));
        extNote->setEnabled(false);
        form->addRow(extNote);

        layout->addLayout(form);
        enableTransitOption(std::optional<bool>());
        layout->addStretch(1);

        if (m_seed) {
            m_urlEdit->setText(m_seed->serverUrl());
            m_serverId = m_seed->serverId();
            m_token = m_seed->token();
            m_userId = m_seed->userId();
            m_extFilter->setText(m_seed->extensions().join(QLatin1Char(' ')));
        } else {
            m_extFilter->setText(App::defaultMediaExtensions().join(QLatin1Char(' ')));
        }
        updateAuthUi();

        connect(m_authButton, &QPushButton::clicked, this, [this] {
            if (signedIn()) {
                // 只清页面凭据，未落盘：accept 经 build() 才生效
                m_serverId.clear();
                m_token.clear();
                m_userId.clear();
                updateAuthUi();
                return;
            }
            // 先校验再进对话框，避免任务里拼出相对 URL
            if (const std::optional<QString> error =
                    EmbyProvider::validateInput(m_urlEdit->text())) {
                // 标题复用提供者显示名，不新增待翻译串
                QMessageBox::warning(this, EmbyProvider::displayName(), *error);
                return;
            }
            EmbySignInDialog dialog(urlValue(), m_registry, this);
            dialog.exec();
            const EmbyAuthResult &r = dialog.result();
            if (r.accessToken.isEmpty())
                return;
            m_serverId = r.serverId;
            m_token = r.accessToken;
            m_userId = r.userId;
            updateAuthUi();
        });
        connect(m_testButton, &QPushButton::clicked, this, [this] {
            m_testButton->setEnabled(false);
            // 点击时刻的凭据快照
            const QString url = urlValue();
            const QString serverId = m_serverId;
            const QString token = m_token;
            const QString userId = m_userId;
            const bool signedInNow = credentialsComplete(serverId, token, userId);
            const auto registry = m_registry;
            auto watcher = new QFutureWatcher<EmbyTestOutcome>(this);
            connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
                watcher->deleteLater();
                const EmbyTestOutcome outcome = watcher->result();
                if (outcome.ok)
                    QMessageBox::information(this, tr("Test Result"), outcome.message);
                else
                    QMessageBox::warning(this, tr("Test Result"), outcome.message);
                m_testButton->setEnabled(true);
            });
            watcher->setFuture(QtConcurrent::run([url, token, userId, signedInNow,
                                                  registry]() -> EmbyTestOutcome {
                const auto client = registry ? registry->resolve<HttpClient>() : nullptr;
                if (!client) {
                    return {false, trText(QT_TRANSLATE_NOOP("EmbyProvider",
                                                            "HTTP client is not available."))};
                }
                if (url.isEmpty())
                    return {false,
                            trText(QT_TRANSLATE_NOOP("EmbyProvider", "Enter the server URL."))};
                if (!signedInNow) {
                    // 免鉴权端点：测服务器可达性
                    const HttpClient::Response resp = client->exec(assembleApiRequest(
                        url, {}, QStringLiteral("/System/Info/Public"), QByteArrayLiteral("GET")));
                    if (resp.status == 200 && !resp.canceled && resp.error.isEmpty())
                        return {true,
                                trText(QT_TRANSLATE_NOOP("EmbyProvider", "Server is reachable."))};
                    return {false, apiRequestError(resp)};
                }
                const HttpClient::Response resp = client->exec(
                    assembleApiRequest(url, token, QStringLiteral("/Users/%1/Views").arg(userId),
                                       QByteArrayLiteral("GET")));
                if (resp.status == 401)
                    return {false, trText(QT_TRANSLATE_NOOP(
                                       "EmbyProvider", "Credentials rejected by the server."))};
                if (resp.status == 200 && !resp.canceled && resp.error.isEmpty())
                    return {true,
                            trText(QT_TRANSLATE_NOOP("EmbyProvider", "Credentials are valid."))};
                return {false, apiRequestError(resp)};
            }));
        });
    }

    std::optional<QString> validate() const override {
        return EmbyProvider::validateInput(m_urlEdit->text());
    }

    bool hasChanges() const override {
        return !m_seed || urlValue() != m_seed->serverUrl() || m_serverId != m_seed->serverId() ||
               m_token != m_seed->token() || m_userId != m_seed->userId() ||
               extensionsValue() != m_seed->extensions();
    }

    std::shared_ptr<PlaylistProvider> build() const override {
        return std::make_shared<EmbyProvider>(urlValue(), m_serverId, m_token, m_userId,
                                              extensionsValue(), m_registry);
    }

  private:
    bool signedIn() const { return credentialsComplete(m_serverId, m_token, m_userId); }
    QString urlValue() const { return EmbyProvider::normalizeServerUrl(m_urlEdit->text()); }
    QStringList extensionsValue() const { return Util::parseExtensions(m_extFilter->text()); }

    // 绿 / 灰用 CSS 关键字色，亮暗主题下均可读；登录后禁 URL：地址与凭据成对生效
    void updateAuthUi() {
        const bool isSignedIn = signedIn();
        m_statusLabel->setStyleSheet(isSignedIn ? QStringLiteral("color: green;")
                                                : QStringLiteral("color: gray;"));
        m_statusLabel->setText(isSignedIn ? tr("Signed In") : tr("Not Signed In"));
        m_authButton->setText(isSignedIn ? tr("Sign Out") : tr("Sign In…"));
        m_urlEdit->setEnabled(!isSignedIn);
    }

    const EmbyProvider *m_seed = nullptr;
    std::shared_ptr<ServiceRegistry> m_registry;
    QLineEdit *m_urlEdit = nullptr;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_authButton = nullptr;
    QPushButton *m_testButton = nullptr;
    ExtensionFilterEdit *m_extFilter = nullptr;
    QString m_serverId;
    QString m_token;
    QString m_userId;
};

ProviderSettingsPage *createEmbySettingsPage(const PlaylistProvider *seed,
                                             const std::shared_ptr<ServiceRegistry> &registry,
                                             QWidget *parent) {
    return new EmbySettingsPage(seed ? static_cast<const EmbyProvider *>(seed) : nullptr, registry,
                                parent);
}

// 文件内定义 Q_OBJECT 类，AUTOMOC 要求显式包含同名 .moc
#include "EmbyProvider.moc"
