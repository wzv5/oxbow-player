#pragma once

#include "pch.h"

#include "HttpClient.h"
#include "PlaylistProvider.h"

class ProviderSettingsPage;

inline constexpr char kEmbyProviderKey[] = "emby";
inline constexpr char kEmbyProviderName[] = QT_TRANSLATE_NOOP("EmbyProvider", "Emby");

// Emby 服务器提供者（N244）：一个实例绑定一个服务器连接。根浏览走
// /Users/<userId>/Views（Emby 无 /UserViews），子层经 /Items?parentId= 逐层钻取。
// 条目身份 URN emby://<serverId>/<type>/<itemId>；token 只进 HTTP 请求头，不进实体、
// 不落播放串，故恒转接。已登录判据：serverId、token、userId 三者均非空，不保存
// 用户名与密码。
class EmbyProvider : public PlaylistProvider {
  public:
    // serverUrl 须为 normalizeServerUrl 定形后的基 URL；extensions 为空表 = 不过滤
    EmbyProvider(const QString &serverUrl, const QString &serverId, const QString &token,
                 const QString &userId, const QStringList &extensions,
                 const std::shared_ptr<ServiceRegistry> &registry);

    QString typeKey() const override;
    std::expected<Enumeration, QString> enumerate(const QStringList &parent = {}) const override;
    bool supportsModify() const override;
    bool supportsSort() const override;

    TransitCapability transitCapability() const override;
    std::shared_ptr<StreamEndpoint> createStreamEndpoint() const override;

    static QString displayName();

    // 幂等：trim、缺 scheme 补 http://、去尾斜杠；保留 path 段作 API 路径前缀
    static QString normalizeServerUrl(const QString &text);
    // 不做连通性探测；拒绝带 userinfo 的 URL，避免账号密码随 embyUrl 落盘
    static std::optional<QString> validateInput(const QString &rawUrl);

    QString serverUrl() const { return m_serverUrl; }
    QString serverId() const { return m_serverId; }
    QString token() const { return m_token; }
    QString userId() const { return m_userId; }
    QStringList extensions() const { return m_extensions; }

    void saveSettings(QSettings &settings) const override;

    static std::shared_ptr<PlaylistProvider> load(QSettings &settings,
                                                  const std::shared_ptr<ServiceRegistry> &registry);

  private:
    // 统一注入 Authorization 与 Accept
    HttpClient::Request makeApiRequest(const QString &path) const;

    QString m_serverUrl; // 无尾斜杠；可含反向代理子路径
    QString m_serverId;
    QString m_token;
    QString m_userId;
    QStringList m_extensions; // 空表 = 不过滤
};

// seed 为同类型存量提供者（新建 / 换类型传 nullptr）
ProviderSettingsPage *createEmbySettingsPage(const PlaylistProvider *seed,
                                             const std::shared_ptr<ServiceRegistry> &registry,
                                             QWidget *parent);
