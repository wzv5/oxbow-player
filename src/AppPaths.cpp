#include "pch.h"

#include "AppPaths.h"
#include "core_shim_common.h"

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

// 以本函数地址反查核心插件自身模块文件：动态形态的 oxbowcore.dll 与静态形态的
// main.dll 靠同一处覆盖，两平台共用 dladdr，拿到的都是模块绝对路径；失败返回空串
QString coreModulePath() {
#ifdef Q_OS_WIN
    HMODULE hModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&coreModulePath), &hModule))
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
    if (!dladdr(reinterpret_cast<void *>(&coreModulePath), &info) || !info.dli_fname)
        return {};
    const QString modulePath = QString::fromUtf8(info.dli_fname);
#endif
    return modulePath;
}

} // namespace

bool isPluginLayout(const QString &modulePath) {
#ifdef Q_OS_MACOS
    return false;
#endif
    if (modulePath.isEmpty())
        return false;
    const QDir dir = QFileInfo(modulePath).dir();
    if (dir.dirName() != QStringLiteral("oxbow"))
        return false;
#ifdef Q_OS_WIN
    return QFileInfo(dir.filePath(QStringLiteral("main.dll"))).exists();
#else
    return QFileInfo(dir.filePath(QStringLiteral("main.so"))).exists();
#endif
}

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

bool initializePaths(const QString &hostIniDir) {
    AppPaths &self = AppPaths::instance();
    if (self.m_initialized)
        return !self.m_iniFile.isEmpty();
    self.m_initialized = true;

    const QString modulePath = coreModulePath();
    self.m_pluginDir = modulePath.isEmpty() ? QString() : QFileInfo(modulePath).absolutePath();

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
        // 只读目录下 QSettings 静默失败，故先做写探针。插件目录档只认目录形状（N218）：
        // 宿主安装目录、构建目录、--script= 散装模块均不落
        if (isPluginLayout(modulePath) && writableDir(self.m_pluginDir))
            iniFile = QDir(self.m_pluginDir).filePath(kIniFileName);
        if (iniFile.isEmpty()) {
            // 末档与 shim 缺省同源（N218）：Qt 标准位置在 macOS 落 Preferences，与 shim
            // 分叉，空返回值还会拼出 CWD 相对路径
            const QString fallback =
                QString::fromStdU16String(App::Common::userConfigDir().u16string());
            if (!fallback.isEmpty() && QDir().mkpath(fallback) && writableDir(fallback))
                iniFile = QDir(fallback).filePath(kIniFileName);
        }
    }
    self.m_iniFile = iniFile;
    // 失败不填落点（N218）：空 iniFile 的 absolutePath 会归一成 CWD，留空才是「未填」
    self.m_iniDir = iniFile.isEmpty() ? QString() : QFileInfo(iniFile).absolutePath();
    return !iniFile.isEmpty();
}

} // namespace App
