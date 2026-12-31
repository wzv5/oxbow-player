#include "pch.h"

#include "ReporterSwitchCatalog.h"

#include "Logging.h"
#include "providers/EmbyProvider.h"
#include "providers/JellyfinProvider.h"

namespace {
// 账目行的定义处：行以命名常量出生、由 buildSwitches 组装成表，具名单行出口认常量不认
// 行序（"第 0 行是 Jellyfin"这种位置假设一旦有人插队就静默错位——设置页那一项会去读写
// 别家的键，正是本表要消灭的那类漏配）
constexpr ReporterSwitch kJellyfinRow{"reportJellyfin", kJellyfinProviderKey, true};
constexpr ReporterSwitch kEmbyRow{"reportEmby", kEmbyProviderKey, true};

// 登记表自检（ProviderCatalog::buildCatalog 同层）：行非空、iniKey 与 reporterKey 各自
// 互不相同。空键与重复键一律记一条警告显影、不阻断启动（同 ProviderCatalog 与 R4 数据
// 目录自检的口径）；Debug 期另断言表非空——表为空即聚合点漏配，消费方处处拿到空表
std::vector<ReporterSwitch> buildSwitches() {
    std::vector<ReporterSwitch> table = {kJellyfinRow, kEmbyRow};
    QSet<QString> iniKeys;
    QSet<QString> reporterKeys;
    for (size_t i = 0; i < table.size(); ++i) {
        const QString ini = QString::fromLatin1(table[i].iniKey);
        const QString reporter = QString::fromLatin1(table[i].reporterKey);
        if (ini.isEmpty())
            OXBOW_LOG_WARNING() << "ReporterSwitchCatalog: row" << i << "carries an empty ini key";
        else if (iniKeys.contains(ini))
            OXBOW_LOG_WARNING() << "ReporterSwitchCatalog: duplicate ini key" << ini;
        if (reporter.isEmpty())
            OXBOW_LOG_WARNING() << "ReporterSwitchCatalog: row" << i
                                << "carries an empty reporter key";
        else if (reporterKeys.contains(reporter))
            OXBOW_LOG_WARNING() << "ReporterSwitchCatalog: duplicate reporter key" << reporter;
        iniKeys.insert(ini);
        reporterKeys.insert(reporter);
    }
    Q_ASSERT(!table.empty());
    return table;
}
} // namespace

const std::vector<ReporterSwitch> &reporterSwitches() {
    static const std::vector<ReporterSwitch> table = buildSwitches();
    return table;
}

const ReporterSwitch &jellyfinSwitch() { return kJellyfinRow; }
const ReporterSwitch &embySwitch() { return kEmbyRow; }

QHash<QString, bool> readReporterSwitchValues(const QString &configFile) {
    std::optional<QSettings> ini;
    if (!configFile.isEmpty())
        ini.emplace(configFile, QSettings::IniFormat);
    QHash<QString, bool> values;
    for (const ReporterSwitch &row : reporterSwitches()) {
        const bool enabled = ini ? ini->value(QLatin1String(row.iniKey), row.defaultValue).toBool()
                                 : row.defaultValue; // ini 不可用即整行落兜底
        values.insert(QLatin1String(row.reporterKey), enabled);
    }
    return values;
}

// 按在册键逐键判断：存在这种列表且该种列表的上报开着才算开，无在册列表的行不参与；
// 未登记的键按启用处理（表外报告者不进设置目录）
bool anyEnabled(const QHash<QString, bool> &values, const std::vector<QString> &registeredKeys) {
    for (const QString &key : registeredKeys) {
        const auto it = values.constFind(key);
        if (it == values.cend() || it.value())
            return true;
    }
    return false;
}
