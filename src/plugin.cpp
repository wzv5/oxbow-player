// 核心本体（target oxbowcore）：mpv_open_cplugin 与 oxbow_entry 两入口并存（N139），
// 都进 run() 阻塞至退出。入口线程由宿主决定：插件是 mpv 脚本线程，独立宿主是进程
// 主线程（macOS 的 Qt 主线程约束由此满足）。Windows 由加载壳代填 pfn_* 或本模块
// 自部署为 main.dll，POSIX 的未定义 mpv_* 由宿主全局作用域解析。

#include "pch.h"

#include <mpv/client.h>
#include <mpv/stream_cb.h> // N52：mpv_stream_cb_add_ro 声明

// 未直接使用：只为让 QtSvg 常驻本模块
#include <QtSvg/QSvgRenderer>

#include "AppPaths.h"
#include "Constants.h"
#include "ExternalTool.h"
#include "Logging.h"
#include "MainWindow.h"
#include "MediaInfoHelper.h"
#include "Util.h" // N164：安全模式环境变量解析复用公共字符串布尔出口
#include "Version.h"
#include "VideoBackend.h"
#include "core_shim_common.h"
#include "mpvbridge/MpvController.h"
#include "platform/PlatformUtil.h"
#include "platform/ScreensaverInhibitor.h"
#ifdef Q_OS_MACOS
#include "platform/MacAppEvents.h" // N139：应用级打开 / 终止请求
#endif
#include "singleinstance/InstanceChannel.h"
#include "singleinstance/MultiOpenMode.h"
#include "streams/StreamRelay.h"
#include "ui/VideoSurface.h" // N188：attach 重试节拍与缩略图引擎共用
#ifdef OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER
#include "installer/DependencyCatalog.h" // N206：随包组件清单
#include "installer/DependencySwap.h"    // N150：启动清理上一轮安装器的临时根
#endif
#ifdef Q_OS_WIN
#include "platform/TaskbarIntegration.h"
#endif

constexpr unsigned long kMinimumMpvClientApiVersion = MPV_MAKE_VERSION(2, 4);

// 早期门禁失败时日志层尚未装配，走 Qt 警告通道
static void logBeforeLogging(const QString &message) {
    qWarning("[%s] %s", App::nameInternal, qPrintable(message));
}

// shim 不自检 API 版本（N139），过旧宿主只能在这里得到诊断
static bool clientApiTooOld() {
    const unsigned long hostApiVersion = mpv_client_api_version();
    if (hostApiVersion >= kMinimumMpvClientApiVersion)
        return false;
    logBeforeLogging(QStringLiteral("mpv client API 2.4 or newer is required; host reports %1.%2")
                         .arg(hostApiVersion >> 16)
                         .arg(hostApiVersion & 0xffff));
    return true;
}

// 判据要读 ini、让位行要进日志，故应用名 → 路径 → 日志须先就位（N139）；配置目录
// 三档全不可用返回 false
static bool ensureEarlySetup(mpv_handle *handle) {
    if (!qApp)
        QCoreApplication::setApplicationName(QString::fromLatin1(App::nameExternal));
    QString hostIniDir;
    if (App::shimVersion() != 0)
        hostIniDir = MpvController::resolveConfigDir(handle);
    if (!App::initializePaths(hostIniDir))
        return false;
    Logging::install(App::paths().iniFile());
    return true;
}

// launchFiles：独立宿主交来的启动文件，等视频面接上再开流
static int run(mpv_handle *handle, const QStringList &launchFiles);

// 脚本接口按 client 名 oxbow 寻址，名字判给别人时发来的消息不再到这里。主体的播放与
// 界面不受影响，故只在窗口起来后提示一次，不拦启动
static void warnIfScriptNameTaken(QWidget *parent, mpv_handle *handle) {
    const QString name = QString::fromUtf8(mpv_client_name(handle));
    if (name == QStringLiteral("oxbow"))
        return;
    OXBOW_LOG_WARNING() << "script interface name 'oxbow' is taken, this instance is '" << name
                        << "'";
    // 非模态：exec() 会开嵌套循环，压住 attach 节拍与 mpv 的 preload hook
    auto *box = new QMessageBox(
        QMessageBox::Warning, QCoreApplication::translate("Oxbow", "Script Interface Unavailable"),
        QCoreApplication::translate(
            "Oxbow",
            "Another script named \"oxbow\" is loaded, so this instance is registered as \"%1\" "
            "and messages addressed to \"oxbow\" do not reach it. Remove the conflicting script "
            "from the scripts directory.")
            .arg(name),
        QMessageBox::Ok, parent);
    box->setWindowModality(Qt::NonModal);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->show();
}

// 安装内嵌翻译：language 键空/auto 跟随系统，en 用原文，其余按 QLocale 加载
// :/i18n 资源，失败静默回退原文
static void installTranslator(const QString &configFile) {
    if (!qApp)
        return;
    QString lang;
    {
        QSettings s(configFile, QSettings::IniFormat);
        lang = s.value(QStringLiteral("language"), App::languageDefault()).toString().trimmed();
    }
    auto *translator = new QTranslator(qApp);
    bool loaded = false;
    if (lang.isEmpty() || lang.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0) {
        loaded = translator->load(QLocale(), QStringLiteral("oxbow"), QStringLiteral("_"),
                                  QStringLiteral(":/i18n"));
    } else if (lang.compare(QStringLiteral("en"), Qt::CaseInsensitive) == 0) {
        loaded = false;
    } else {
        const QLocale loc(lang);
        if (translator->load(loc, QStringLiteral("oxbow"), QStringLiteral("_"),
                             QStringLiteral(":/i18n")))
            loaded = true;
        else if (translator->load(QStringLiteral("oxbow_") + lang, QStringLiteral(":/i18n")))
            loaded = true;
    }
    if (loaded) {
        QCoreApplication::installTranslator(translator);
    } else {
        delete translator;
    }
}

// ——N164：安全模式——
// 启动期发现外部控制面（窗口族选项、IPC、运行形态）命中即整体让位：wid 嵌入下这些
// 属性的回读是假真相，把窗口与控制权交回 mpv

// 判据 2 的命令行清单；fs 与 script 是别名，标记落在 fullscreen / scripts 上，不单列
constexpr const char *const kSafeModeCmdlineAvoid[] = {
    // A：窗口状态与几何
    "border",
    "title-bar",
    "fullscreen",
    "ontop",
    "window-maximized",
    "window-minimized",
    "window-scale",
    "geometry",
    "autofit",
    "autofit-larger",
    "autofit-smaller",
    "screen",
    "screen-name",
    "fs-screen",
    "fs-screen-name",
    "keepaspect-window",
    "snap-window",
    "force-window-position",
    "auto-window-resize",
    "hidpi-window-scale",
    "title",
    "show-in-taskbar",
    "window-dragging",
    "focus-on",
    "on-all-workspaces",
    // B：外部控制入口与运行形态
    "input-ipc-server",
    "input-ipc-client",
    "scripts",
    "idle",
    "keep-open",
    "force-window",
    "o",
    "input-vo-keyboard",
};

// 读取失败按不命中处理
static bool safeModeSetFromCmdline(mpv_handle *handle, const char *name) {
    const QByteArray prop = QByteArray("option-info/") + name + "/set-from-commandline";
    int flag = 0;
    if (mpv_get_property(handle, prop.constData(), MPV_FORMAT_FLAG, &flag) < 0)
        return false;
    return flag != 0;
}

// vo / gpu-context：命令行给具体值即让位，空串 / 读不到 / 单值 auto 不算
static QString safeModeExplicitBackend(mpv_handle *handle, const char *name, const char *property) {
    if (!safeModeSetFromCmdline(handle, name))
        return QString();
    const QString value = MpvController::propertyString(handle, property);
    if (value.isEmpty() || value == QLatin1String("auto"))
        return QString();
    return QStringLiteral("%1=%2").arg(QLatin1String(name), value);
}

// 档位与三条判据。返回让位原因（档位 + 判据 / 属性名），空串即不避让
static QString safeModeShouldYield(mpv_handle *handle, const QString &iniFile) {
    // OXBOW_SAFE_MODE 优先于 ini；档 2 只由环境变量给出。值不等于 2 且解析不出真伪
    // （空串 / 乱串）按未设置处理，继续走 ini
    const QString raw = qEnvironmentVariable("OXBOW_SAFE_MODE").trimmed();
    if (raw == QLatin1String("2"))
        return QStringLiteral("tier 2: OXBOW_SAFE_MODE=2, plugin disabled");
    const std::optional<bool> env = Util::parseBoolString(raw);
    if (env && !*env)
        return QString(); // 显式假覆盖 ini 的开，是档 2 之外的逃生口
    if (!env) {
        // ini 只吃 bool（QVariant 口径），手写其余非空串同落档 1、不产生档 2
        QSettings s(iniFile, QSettings::IniFormat);
        if (!s.value(QStringLiteral("safeMode"), App::safeModeDefault()).toBool())
            return QString();
    }

    // 判据 1：形态。读不到按保守命中；不问 set-from-commandline——pseudo-gui 由宿主
    // 注入 argv，问了会把正常 GUI 启动误判成外部控制。
    // 走 options/ 通道：裸名到 mpv 0.42 才是只读属性
    const QString opMode = MpvController::propertyString(handle, "options/player-operation-mode");
    if (opMode != QLatin1String("pseudo-gui"))
        return QStringLiteral("tier 1: player-operation-mode=%1 (not pseudo-gui)").arg(opMode);

    // 判据 2：命令行控制面，逐项查、命中即让位，不读满整表
    for (const char *const name : kSafeModeCmdlineAvoid) {
        if (safeModeSetFromCmdline(handle, name))
            return QStringLiteral("tier 1: command-line option '%1'").arg(QLatin1String(name));
    }

    // vo / gpu-context：命令行给出具体后端即让位，不纠结值是否"可兼容"
    if (const QString hit = safeModeExplicitBackend(handle, "vo", "options/vo"); !hit.isEmpty())
        return QStringLiteral("tier 1: command-line option '%1'").arg(hit);
    if (const QString hit = safeModeExplicitBackend(handle, "gpu-context", "options/gpu-context");
        !hit.isEmpty())
        return QStringLiteral("tier 1: command-line option '%1'").arg(hit);

    // 判据 3：IPC 现值非空即命中，不检测来源
    if (!MpvController::propertyString(handle, "options/input-ipc-server").isEmpty() ||
        !MpvController::propertyString(handle, "options/input-ipc-client").isEmpty())
        return QStringLiteral("tier 1: input-ipc-server/input-ipc-client present");
    return QString();
}

static MultiOpen::Mode multiOpenMode(const QString &configFile) {
    QSettings s(configFile, QSettings::IniFormat);
    return MultiOpen::parse(s.value(QLatin1String(MultiOpen::kIniKey)).toString());
}

// 插件形态的启动文件从宿主 playlist 取：mpv 在脚本加载前已把命令行文件入队，
// 此刻读到的即首次启动实际播放的列表（含 --playlist= 展开项）
static QStringList hostStartupFiles(mpv_handle *handle, const QStringList &launchFiles) {
    if (App::shimVersion() != 0)
        return launchFiles;
    QStringList out;
    mpv_node node;
    if (mpv_get_property(handle, "playlist", MPV_FORMAT_NODE, &node) < 0)
        return out;
    if (node.format == MPV_FORMAT_NODE_ARRAY) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node &entry = node.u.list->values[i];
            if (entry.format != MPV_FORMAT_NODE_MAP)
                continue;
            for (int k = 0; k < entry.u.list->num; ++k) {
                if (qstrcmp(entry.u.list->keys[k], "filename") != 0 ||
                    entry.u.list->values[k].format != MPV_FORMAT_STRING)
                    continue;
                const QString name = QString::fromUtf8(entry.u.list->values[k].u.string);
                if (!name.isEmpty())
                    out.append(name);
                break;
            }
        }
    }
    mpv_free_node_contents(&node);
    return out;
}

// 同步 quit：异步变体会把退出落到播放开始之后，短暂自建顶层窗
static void forwardQuitHost(mpv_handle *handle) {
    const char *args[] = {"quit", nullptr};
    mpv_command(handle, args);
}

enum class StartupRole { Master, Standalone, Forwarded, Failed };

// Acked / Failed 是终局，其余结局交空值继续判定
static std::optional<StartupRole> forwardTerminalRole(InstanceChannel::ForwardResult result) {
    switch (result) {
    case InstanceChannel::ForwardResult::Acked:
        return StartupRole::Forwarded;
    case InstanceChannel::ForwardResult::Failed:
        return StartupRole::Failed;
    case InstanceChannel::ForwardResult::NoListener:
    case InstanceChannel::ForwardResult::Unreachable:
        return std::nullopt;
    }
    return std::nullopt;
}

static StartupRole determineStartupRole(InstanceChannel *channel, const QStringList &files) {
    if (const auto forwarded = forwardTerminalRole(InstanceChannel::forward(files)))
        return *forwarded;
    if (channel->startListening())
        return StartupRole::Master;
    const InstanceChannel::ForwardResult retried = InstanceChannel::forward(files);
    if (const auto forwarded = forwardTerminalRole(retried))
        return *forwarded;
    if (retried == InstanceChannel::ForwardResult::NoListener) {
        // 确认无监听者，清理陈旧端点后重听一次
        InstanceChannel::removeStaleEndpoint();
        return channel->startListening() ? StartupRole::Master : StartupRole::Standalone;
    }
    return StartupRole::Standalone;
}

// 日志层尚未装配，非法值随 unexpected 带回，装好日志再落
std::expected<BackendChoice, QString> videoBackendFromIni(const QString &configFile) {
    QSettings settings(configFile, QSettings::IniFormat);
    const QString value =
        settings.value(QStringLiteral("videoBackend"), App::videoBackendDefault()).toString();
    if (const auto choice = backendChoiceFromName(value))
        return *choice;
    return std::unexpected(value);
}

// 构造 QApplication 前按偏好施加 QPA：只有 Wayland 会话的 wid 偏好需要强制 xcb（Linux 专属）
static void applyQpaPlatform(BackendChoice choice) {
#ifdef Q_OS_LINUX
    if (qApp)
        return;
    const QString explicitPlatform = qEnvironmentVariable("QT_QPA_PLATFORM");
    // Wayland 会话的 wid 偏好必须经 XWayland；其余组合交给 Qt 默认（X11 落 xcb、
    // OpenGL 落 wayland），不插手
    if (Platform::isWaylandSession() && choice != BackendChoice::OpenGL) {
        qputenv("QT_QPA_PLATFORM", "xcb");
        OXBOW_LOG_INFO() << "QPA=xcb (wayland session, wid preferred)";
    } else if (!explicitPlatform.isEmpty()) {
        OXBOW_LOG_INFO().noquote() << "QPA=" << explicitPlatform << " (from QT_QPA_PLATFORM)";
    }
#else
    Q_UNUSED(choice);
#endif
}

// 构造 QApplication 后解析后端
static Backend resolveBackend(BackendChoice choice) {
    // wid 没有可用面（原生 Wayland 无可嵌 XID、macOS 无 wid 实现）→ 偏好一律落 OpenGL
    if (!Platform::widEmbeddingSupported())
        return Backend::OpenGL;
    if (choice == BackendChoice::OpenGL)
        return Backend::OpenGL;
    return Backend::Wid; // wid 优先，auto 也落此
}

// 外部宿主先占了画面归属即让位：wid 读回 -1 才算没设（mpv 缺省），0 表示要嵌桌面 /
// 根窗，同样算外部占位，读不到按未配置处理；走 render API 的宿主则把 vo 钉成 libmpv，
// 名单按序尝试，只看首项
static bool surfaceOwnedElsewhere(mpv_handle *handle) {
    int64_t wid = -1;
    if (mpv_get_property(handle, "wid", MPV_FORMAT_INT64, &wid) >= 0 && wid >= 0)
        return true;
    char *value = mpv_get_property_string(handle, "vo");
    const QString first =
        QString::fromUtf8(value ? value : "").section(QLatin1Char(','), 0, 0).trimmed();
    if (value)
        mpv_free(value);
    return first == QStringLiteral("libmpv");
}

extern "C" MPV_EXPORT int mpv_open_cplugin(mpv_handle *handle) {
    // 宿主探针（N139）：主 exe 导出 oxbow_shim_version 即让位，不碰任何 Qt 对象
    if (const int shim = App::shimVersion(); shim != 0) {
        logBeforeLogging(
            QStringLiteral("oxbow host detected (shim version %1); yielding").arg(shim));
        return 0;
    }
    logBeforeLogging(QStringLiteral("starting in plugin form"));

    if (clientApiTooOld())
        return 0;

    // 外部宿主占着画面就让位，让位不算失败
    if (surfaceOwnedElsewhere(handle))
        return 0;

    // 本模块不用 QSvgRenderer，构造一次只为留下 QtSvg 导入项：svg 图标引擎自身导入 QtSvg，
    // 而插件目录不在标准库搜索序里，模块不先常驻则插件加载不上、图标全空且不报错。
    // 必须真调用——裸取地址会被优化器折叠，导入项静默消失
    {
        QSvgRenderer svgAnchor;
        Q_UNUSED(svgAnchor);
    }

    // 配置目录三档全不可用即加载失败（N218）
    if (!ensureEarlySetup(handle)) {
        logBeforeLogging(QStringLiteral("no writable configuration directory available"));
        return -1;
    }

    // 安全模式（N164）：命中即让位（return 0 不算失败），不建窗口、不下发定值、
    // 不注册协议、不起事件线程。判据读 ini、让位行进日志，故前面先装配
    if (const QString yieldReason = safeModeShouldYield(handle, App::paths().iniFile());
        !yieldReason.isEmpty()) {
        OXBOW_LOG_INFO().noquote()
            << QStringLiteral("safe mode: %1, yielding to mpv").arg(yieldReason);
        return 0;
    }

    return run(handle, {});
}

extern "C" MPV_EXPORT int oxbow_entry(mpv_handle *handle, int fileCount, const char *const *files) {
    // 独立宿主入口（N139）：主线程调用，没有插件形态的让位判据
    if (clientApiTooOld())
        return 0;
    // 配置目录三档全不可用（N218）：交错误码由 shim 收口，核心不构造 QApplication
    if (!ensureEarlySetup(handle))
        return App::Common::kErrorConfigUnavailable;
    QStringList launchFiles;
    if (files) {
        for (int i = 0; i < fileCount; ++i)
            if (files[i])
                launchFiles.append(QString::fromUtf8(files[i]));
    }
    return run(handle, launchFiles);
}

// 两形态共用的入口主体（N139）：重入闸居首，撞闸即返回；让位判据只在插件形态入口
static int run(mpv_handle *handle, const QStringList &launchFiles) {
    static bool started = false;
    if (started) {
        logBeforeLogging(QStringLiteral("another instance owns the entry; giving up"));
        return 0;
    }
    started = true;

    const QString configFile = App::paths().iniFile();
    // 无可选后端的平台不读偏好（N139：macOS 只有 render API 一条路），存量 ini 值不作数
    BackendChoice requestedChoice = BackendChoice::Auto;
    if (Platform::videoBackendSelectable()) {
        const auto backendResult = videoBackendFromIni(configFile);
        if (backendResult)
            requestedChoice = *backendResult;
        else
            OXBOW_LOG_WARNING() << "invalid videoBackend value '" << backendResult.error()
                                << "'; using auto";
    }

    // argc/argv 的生命周期必须覆盖整个进程
    static int argc = 1;
    static char *argv[] = {App::nameInternal, nullptr};

    // 只销毁自己创建的 QApplication，进程里可能有先加载的其它 Qt 插件
    const bool ownsQApp = !qApp;
    if (!qApp) {
        // 渲染路着色器为 GLSL 150 core；默认格式须先于任何 context（含 Qt 内部的分享
        // context）定下，只能在此设。不按后端分档：无 GL 时 Qt 不建 context，格式不生效
        QSurfaceFormat format;
        format.setVersion(3, 2);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QSurfaceFormat::setDefaultFormat(format);
        applyQpaPlatform(requestedChoice);
        // 有意不 delete：QApplication 须与进程同生命周期
        (void)new QApplication(argc, argv);
        // N111：Qt 构造会把 LC_NUMERIC 离开 "C"，libmpv 要求恒为 "C"（client.h
        // 「C environment」），违者 mpv_create 失败——复位一次覆盖后续创建点
        setlocale(LC_NUMERIC, "C");
        // 退出只由 MPV_EVENT_SHUTDOWN 收口：Qt 默认末窗即退会抢先返回，入口一返回
        // mpv 即销毁句柄，与仍在拆核心的主线程互等死锁
        QApplication::setQuitOnLastWindowClosed(false);
    }

    // 必须在任何窗口创建之前落地
    qApp->setWindowIcon(QIcon(App::appIconPath()));
    // 仅独立宿主形态声明桌面身份；插件形态刻意留空，身份随宿主 mpv——钉成
    // oxbow-player 会让桌面按缺失的 oxbow 主题图标短路掉任务栏图标（N223）
    if (App::shimVersion() != 0)
        QGuiApplication::setDesktopFileName(QString::fromLatin1(App::nameExternal));

    // QApplication 之后定案：auto 按平台选可用后端（wid 优先）；wid 没有可用面的会话落 OpenGL
    const Backend requestedBackend = resolveBackend(requestedChoice);
    if (requestedChoice == BackendChoice::Wid && requestedBackend == Backend::OpenGL)
        OXBOW_LOG_WARNING() << "wid is unavailable on this session; using opengl instead";
    OXBOW_LOG_INFO() << "video backend preference=" << backendChoiceName(requestedChoice)
                     << " resolved=" << backendName(requestedBackend);

#ifdef OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER
    // 启动清理：删安装器留在安装根的整个 .oxbow-install/。不做跨启动的备份恢复——崩在
    // 交换窗口里就重装该项；删不掉的项只记日志、不阻断启动（只读部署下删不掉是常态），
    // 安装器打开时再清一次
    DependencySwap::cleanupTempRoot(App::paths().iniDir());

    // N206：随包副本在预载之前登记进安装根——安装器只认 ini 根，宿主形态下插件目录与它
    // 分居两层；晚于预载则本次启动用的仍是插件目录那份
    constexpr DependencyCatalog::Id kBundleSeeded[] = {DependencyCatalog::Id::MediaInfo};
    for (const DependencyCatalog::Id id : kBundleSeeded)
        DependencySwap::seedFromBundle(App::paths().iniDir(), App::paths().pluginDir(),
                                       DependencyCatalog::component(id));
#endif

    // N84：启动诊断行，自报版本身份，与 About 对话框同源；有 shim 才补它（N217）
    const int shim = App::shimVersion();
    OXBOW_LOG_INFO().noquote() << (shim != 0
                                       ? App::versionInfo() + QStringLiteral(" shim %1").arg(shim)
                                       : App::versionInfo());

    installTranslator(configFile);

    // 判定须在 MediaInfo 预载、mpv 属性修改与主窗构建之前，转发路径不留配置足迹
    const MultiOpen::Mode openMode = multiOpenMode(configFile);
    // 通道恒建并先随 QApplication 兜底（早退不悬空）：非 IPC 档与回退实例保留通道，
    // 切档时才试监听；主窗出生后经 attachInstanceChannel 转随主窗
    InstanceChannel *channel = new InstanceChannel(openMode, qApp);
    if (MultiOpen::participatesInIpc(openMode)) {
        const QStringList forwardSet =
            InstanceChannel::resolveForwardPaths(hostStartupFiles(handle, launchFiles));
        const StartupRole role = determineStartupRole(channel, forwardSet);
        if (role == StartupRole::Forwarded || role == StartupRole::Failed) {
            const bool failed = role == StartupRole::Failed;
            if (failed)
                QMessageBox::warning(
                    nullptr, QCoreApplication::translate("Oxbow", "Could Not Open Files"),
                    QCoreApplication::translate(
                        "Oxbow", "An existing instance is running but did not respond "
                                 "to the open request. The files were not opened."));
            OXBOW_LOG_INFO() << (failed ? "existing instance did not acknowledge, exiting"
                                        : "open request forwarded to existing instance, exiting");
            delete channel;
            if (ownsQApp)
                delete qApp;
            if (App::shimVersion() == 0) {
                forwardQuitHost(handle);
                return 0;
            }
            // 非 0 退出码由 shim 收口
            return failed ? 1 : 0;
        }
        if (role == StartupRole::Standalone) {
            // 通道不可得按未监听实例继续，不报错、不重试；切档时经 applyMode 再试
            OXBOW_LOG_INFO() << "single instance channel unavailable, starting unmonitored";
        }
    }

    // N142：MediaInfo 库在入口预载——GUI 线程、先于任何元数据扫描，此后工作线程对 shim
    // 只剩只读
    {
        QSettings s(configFile, QSettings::IniFormat);
        MediaInfoHelper::preload(s.value(externalToolIniKey(ExternalTool::MediaInfo)).toString(),
                                 App::paths().iniDir(), App::paths().pluginDir());
    }

    // N143：sub-delay 追加进 --reset-on-next-file——手册载明该选项默认不重置任何项，
    // 不追加则上一个文件调过的字幕偏移会串到下一个文件；复位语义由 mpv 承担。
    // 写只走 change-list append 单条，用户既有项不经插件的手；append 不去重
    // （实测重复调用即累加），故按读回的现值判重后跳过
    {
        const QString current = MpvController::propertyString(handle, "reset-on-next-file");
        const QStringList items = current.split(u',', Qt::SkipEmptyParts);
        const bool already = items.contains(QStringLiteral("all"), Qt::CaseInsensitive) ||
                             items.contains(QStringLiteral("sub-delay"));
        if (!already) {
            const char *args[] = {"change-list", "reset-on-next-file", "append", "sub-delay",
                                  nullptr};
            if (mpv_command(handle, args) < 0)
                OXBOW_LOG_WARNING() << "failed to append sub-delay to reset-on-next-file";
        }
    }

    // N146：AI 字幕缓存目录追加进 --sub-file-paths——此后装载的文件才按 sub-auto 在
    // 该目录自动拾取生成的字幕。每进程只发一次、该选项不落盘，无需判重；-append 单条
    // 不解析转义，绝对路径（mp_path_join_bstr 对绝对路径直通，不会被按媒体目录解析）。
    // iniDir 取空（探针全败）即跳过：没有可写目录就没有缓存可言
    {
        const QString iniDir = App::paths().iniDir();
        if (iniDir.isEmpty()) {
            OXBOW_LOG_WARNING() << "ini dir unavailable, subtitle cache directory not registered";
        } else {
            const QByteArray path =
                QDir::toNativeSeparators(iniDir + QStringLiteral("/subtitles")).toUtf8();
            const char *args[] = {"change-list", "sub-file-paths", "append", path.constData(),
                                  nullptr};
            if (mpv_command(handle, args) < 0)
                OXBOW_LOG_WARNING()
                    << "failed to append subtitle cache directory to sub-file-paths";
        }
    }

    auto *controller = new MpvController(handle);

    // N52：装配硬顺序——install 须早于 startEventThread（首次 wait_event 解除启动
    // 门控后命令行文件即 open 流）、早于任何提供者出生（构造期读盘就要取 relay）；
    // shared_ptr 寿命覆盖 exec() 全程
    auto relay = std::make_shared<StreamRelay>();
    if (!relay->install(handle))
        return 1; // 注册失败让 mpv 记为脚本加载失败

    // N116：主窗构造前按 ini 套样式与配色；入口栈对象寿命覆盖 exec()，主窗只收
    // 非拥有指针做运行期套用
    AppearanceManager appearance;
    {
        QSettings s(configFile, QSettings::IniFormat);
        appearance.apply(
            s.value(QStringLiteral("style"), App::interfaceStyleDefault()).toString(),
            s.value(QStringLiteral("colorScheme"), App::colorSchemeDefault()).toString());
    }

    auto *window = new MainWindow(controller, &appearance, requestedBackend, std::move(relay));
    controller->setParent(window);
    window->attachInstanceChannel(channel);

    // N245：这里只做装配；事件线程尚未启动、观察初值未到，先同步求初态
    auto *screensaver = new ScreensaverInhibitor(window);
    screensaver->setInhibited(controller->shouldInhibitScreensaver());
    QObject::connect(controller, &MpvController::screensaverInhibitChanged, screensaver,
                     [screensaver](bool inhibit) { screensaver->setInhibited(inhibit); });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, screensaver,
                     [screensaver] { screensaver->setInhibited(false); });

#ifdef Q_OS_MACOS
    // N139：Finder 打开与 Cmd+Q 落在 QApplication 上，与窗口无关。打开事件经通道
    // 按当前模式分派，与转发请求同队同门控；macOS 无「打开新窗口」档，通道恒在
    auto *appEvents = new MacAppEvents(
        [channel](const QStringList &files) { channel->submitLocalRequest(files); },
        [window] { window->close(); }, window);
#endif

    // GUI 宿主：列表播完进 idle 而非退出
    mpv_set_property_string(handle, "idle", "yes");
    // EOF 自动前进，循环行为交给 loop-* 设置
    mpv_set_property_string(handle, "keep-open", "no");
    // N97：拖放归插件；wid 嵌入下 mpv 的 vo 子窗照样收得到拖放，不关会叠成两份动作
    mpv_set_property_string(handle, "drag-and-drop", "no");
    // N119：输入与光标显式接管，不搭 mpv 实现细节（wid 嵌入下 VO 子窗
    // EnableWindow(0) 的巧合、光标预推）；光标行为单源于 Qt 层（N67）
    mpv_set_property_string(handle, "input-cursor", "no");
    mpv_set_property_string(handle, "cursor-autohide", "no");

#ifdef Q_OS_LINUX
    // N83：X11 嵌入的输入在事件层关到底（mpv 事件掩码截走指针事件，Qt 收不到
    // 鼠标），旧版 mpv 回退 input-x11-keyboard；Windows 与 macOS 无对应物（焦点在 Qt）。
    // N87：绑定层不干涉——不设 input-default-bindings，未认领按键回落查的正是
    // 那张默认表
    if (mpv_set_property_string(handle, "input-vo-keyboard", "no") != 0)
        mpv_set_property_string(handle, "input-x11-keyboard", "no");
#endif

    // N83：全平台先装伴生组件再 show——xcb 下原生窗口链 show 时才定型，过早取
    // winId 可能被 Qt 重建而失效。N127：任务栏集成必须早于 show()，
    // TaskbarButtonCreated 的原生事件过滤器要先就位；父对象设为主窗，与进程同寿命。
    // N156：主窗句柄终身稳定（全程无框），过滤器装上后全程有效，无重建补装
#ifdef Q_OS_WIN
    new TaskbarIntegration(controller, window);
#endif

    window->show();

    // XWayland + wid 需 x11egl，且必须在 VO 建立前设置
    if (Platform::needsX11Egl(requestedBackend)) {
        OXBOW_LOG_INFO() << "XWayland session: gpu-context=x11egl for wid embedding";
        mpv_set_property_string(handle, "gpu-context", "x11egl");
    }

    // 窗口首帧之后再 attach；事件线程在 attach 有结论后起
    constexpr int kAttachDelayMs = 32;
    QTimer startTimer;
    startTimer.setSingleShot(true);
    startTimer.setInterval(kAttachDelayMs);
    QTimer retryTimer;
    retryTimer.setSingleShot(true);
    retryTimer.setInterval(kAttachRetryIntervalMs);
    // attach 有结论后事件线程必起（不起则关窗等不到 SHUTDOWN），就绪公告与同名脚本提示都随之
    auto announceReady = [&]() {
        controller->startEventThread();
        window->announceScriptReady();
        warnIfScriptNameTaken(window, handle);
    };
    auto tryAttach = [&]() {
        const bool attachedNow = window->attachVideoSurface(handle);
        if (!attachedNow && window->videoSurfaceAttachPending()) {
            // 合成 context 尚未建好：不是失败，按同一节拍再问，等多久由平台决定
            retryTimer.start();
            return;
        }
        retryTimer.stop();
        if (!attachedNow) {
            // vo 置 null：无视频面时装载文件会让 mpv 自建顶层窗
            OXBOW_LOG_ERROR() << "video surface attach failed, backend="
                              << backendName(requestedBackend);
            mpv_set_property_string(handle, "vo", "null");
            QMessageBox::warning(window,
                                 QCoreApplication::translate("Oxbow", "Video Renderer unavailable"),
                                 QCoreApplication::translate(
                                     "Oxbow", "Failed to initialize the selected Video Renderer "
                                              "\"%1\".")
                                     .arg(QString::fromLatin1(backendName(requestedBackend))));
            announceReady();
            // attach 失败（vo 置 null）也放行门控，否则已入队请求滞留
            channel->releaseGate();
            return;
        }

        const Backend actualBackend = window->actualVideoBackend();
        mpv_set_property_string(handle, "force-window", "yes");
        OXBOW_LOG_INFO() << "video backend=" << backendName(actualBackend);

        // 首次 mpv_wait_event 解除启动门控，过早调用会在 wid 生效前自建窗口
        announceReady();

        // 启动文件等视频面接上再开流，否则 mpv 会自建顶层窗；排在 openGate 之前，
        // 应用级打开请求后到仍能接管
        bool firstFile = true;
        for (const QString &file : launchFiles) {
            const QByteArray utf8File = file.toUtf8();
            const char *cmd[] = {"loadfile", utf8File.constData(), firstFile ? "replace" : "append",
                                 nullptr};
            mpv_command(handle, cmd);
            firstFile = false;
        }
#ifdef Q_OS_MACOS
        appEvents->openGate(); // stream_cb 已注册，排队的打开请求此刻交付
#endif
        // 启动文件开流时机即门控放行时刻
        channel->releaseGate();
    };
    QObject::connect(&startTimer, &QTimer::timeout, &startTimer, tryAttach);
    QObject::connect(&retryTimer, &QTimer::timeout, &retryTimer, tryAttach);
    startTimer.start();

    // 只由 SHUTDOWN 收口（onMpvShutdown 内 exit()）：抢先返回会与拆核心互等死锁
    QApplication::exec();
    // 交还 GUI 线程 current 的 GL context：进程退出时线程局部析构会在加载器拆除
    // 阶段再调一次 wglMakeCurrent，AMD Windows 驱动在该时点访问冲突（N236）
    if (QOpenGLContext *context = QOpenGLContext::currentContext())
        context->doneCurrent();
    return 0;
}
