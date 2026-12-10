#include "pch.h"

#include "AppPaths.h"

#ifndef Q_OS_WIN
#include <dlfcn.h> // dladdr：定位核心插件自身模块（Linux .so / macOS Mach-O）
#endif

namespace App {
namespace {

// 配置文件名：小写基名（oxbow.ini），与翻译基名（oxbow_<locale>.qm）同族。
// 只在本文件两处落点使用，故为文件内常量
const QString kIniFileName = QStringLiteral("oxbow.ini");

// 写探针（N147）：Windows 上 isWritable() 不反映 ACL，改以建临时文件判定
bool writableDir(const QString &dir) {
    if (dir.isEmpty())
        return false;
    QTemporaryFile probe(dir + QStringLiteral("/oxbow-XXXXXX.tmp"));
    return probe.open();
}

// 以本函数地址反查核心插件自身模块目录（动态形态 oxbowcore.dll、静态形态部署为
// main.dll 的核心本身、Linux / macOS 的 .so 与 .dylib，同一份代码全覆盖；两平台共用
// dladdr，返回的都是模块绝对路径）
QString coreModuleDir() {
#ifdef Q_OS_WIN
    HMODULE hModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&coreModuleDir), &hModule))
        return {};
    // 缓冲按需倍增（B4）
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = 0;
    while ((n = GetModuleFileNameW(hModule, buf.data(), static_cast<DWORD>(buf.size()))) ==
           buf.size())
        buf.resize(buf.size() * 2);
    const QString modulePath = QString::fromWCharArray(buf.data(), static_cast<int>(n));
#else
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&coreModuleDir), &info) || !info.dli_fname)
        return {};
    const QString modulePath = QString::fromUtf8(info.dli_fname);
#endif
    if (modulePath.isEmpty())
        return {};
    return QFileInfo(modulePath).absolutePath();
}

} // namespace

AppPaths &AppPaths::instance() {
    static AppPaths self;
    return self;
}

const QString &AppPaths::pluginDir() const {
    Q_ASSERT(m_initialized);
    return m_pluginDir;
}

const QString &AppPaths::iniFile() const {
    Q_ASSERT(m_initialized);
    return m_iniFile;
}

const QString &AppPaths::iniDir() const {
    Q_ASSERT(m_initialized);
    return m_iniDir;
}

const AppPaths &paths() { return AppPaths::instance(); }

void initializePaths(const QString &hostIniDir) {
    AppPaths &self = AppPaths::instance();
    if (self.m_initialized)
        return;
    self.m_initialized = true;

    self.m_pluginDir = coreModuleDir();

    QString iniFile;
    // N202：目录已由 resolveConfigDir 复核存在，这里只判可写，不建目录，去尾分隔符
    if (!hostIniDir.isEmpty()) {
        QString dir = hostIniDir;
        while (dir.endsWith(u'/') || dir.endsWith(u'\\'))
            dir.chop(1);
        if (writableDir(dir))
            iniFile = QDir(dir).filePath(kIniFileName);
    }
    if (iniFile.isEmpty()) {
        // 只读目录下 QSettings 静默失败，故先做写探针；回落 Qt 标准位置必须在
        // applicationName 设定之后，否则目录名缺 applicationName 那一层
        if (writableDir(self.m_pluginDir))
            iniFile = QDir(self.m_pluginDir).filePath(kIniFileName);
        if (iniFile.isEmpty()) {
            const QString fallback =
                QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
            QDir().mkpath(fallback);
            iniFile = QDir(fallback).filePath(kIniFileName);
        }
    }
    self.m_iniFile = iniFile;
    self.m_iniDir = QFileInfo(iniFile).absolutePath();
}

} // namespace App
