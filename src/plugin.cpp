// mpv C 插件本体（target oxbowcore）：两平台都导出标准入口 mpv_open_cplugin。
// Windows 动态形态下 mpv 加载部署为 main.dll 的加载壳，本模块由壳加载并代填 pfn_* 表；
// 静态形态下本模块自身就部署为 main.dll，由 mpv 直接加载并填表；Linux 同样直接加载。
// mpv 在独立线程调用入口，可在此建 QApplication 跑事件循环，阻塞本线程不碍 mpv 核心。

#include "pch.h"

#include <mpv/client.h>
#include <mpv/stream_cb.h> // N52：mpv_stream_cb_add_ro 声明

#include "AppPaths.h"
#include "Constants.h"
#include "ExternalTool.h"
#include "Logging.h"
#include "MainWindow.h"
#include "MediaInfoHelper.h"
#include "Util.h" // N164：安全模式环境变量解析复用公共字符串布尔出口
#include "Version.h"
#include "VideoBackend.h"
#include "mpvbridge/MpvController.h"
#include "platform/PlatformUtil.h"
#include "streams/StreamRelay.h"
#include "ui/VideoSurface.h" // N188：attach 重试节拍与缩略图引擎共用
#ifdef OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER
#include "installer/DependencySwap.h" // N150：启动清理上一轮安装器的临时根
#endif
#ifdef Q_OS_WIN
#include "platform/TaskbarIntegration.h"
#endif

constexpr unsigned long kMinimumMpvClientApiVersion = MPV_MAKE_VERSION(2, 4);

// 早期门禁失败时日志层尚未装配，走 Qt 警告通道
static void logBeforeLogging(const QString &message) {
    qWarning("[%s] %s", App::nameAscii, qPrintable(message));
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

// 日志层尚未装配，非法值随 unexpected 带回，装好日志再落
std::expected<BackendChoice, QString> videoBackendFromIni(const QString &configFile) {
    QSettings settings(configFile, QSettings::IniFormat);
    const QString value =
        settings.value(QStringLiteral("videoBackend"), App::videoBackendDefault()).toString();
    if (const auto choice = backendChoiceFromName(value))
        return *choice;
    return std::unexpected(value);
}

// 构造 QApplication 前按偏好施加 QPA：只有 Wayland 会话的 wid 偏好需要强制 xcb
static void applyQpaPlatform(BackendChoice choice) {
#ifdef Q_OS_WIN
    Q_UNUSED(choice);
#else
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
#endif
}

// 构造 QApplication 后解析后端
static Backend resolveBackend(BackendChoice choice) {
    // 原生 Wayland 无可嵌 XID，wid 偏好落 OpenGL
    if (Platform::isNativeWayland())
        return Backend::OpenGL;
    if (choice == BackendChoice::OpenGL)
        return Backend::OpenGL;
    return Backend::Wid; // wid 优先，auto 也落此
}

extern "C" MPV_EXPORT int mpv_open_cplugin(mpv_handle *handle) {
    const unsigned long hostApiVersion = mpv_client_api_version();
    if (hostApiVersion < kMinimumMpvClientApiVersion) {
        logBeforeLogging(
            QStringLiteral("mpv client API 2.4 or newer is required; host reports %1.%2")
                .arg(hostApiVersion >> 16)
                .arg(hostApiVersion & 0xffff));
        return 0;
    }

    static bool started = false;
    if (started)
        return 0;
    started = true;

    // 让位：wid 为正数说明外部宿主（--wid 或其他插件）先占了画面归属，再接手只会
    // 双 vo 互相覆盖。-1（未配置默认，mpv 自己的窗口）与 0（root 壁纸，手册
    // options-wid）都无外部宿主；属性读不到按未配置处理
    int64_t existingWid = -1;
    if (mpv_get_property(handle, "wid", MPV_FORMAT_INT64, &existingWid) >= 0 && existingWid > 0)
        return 0; // 让位不算失败

    // argc/argv 的生命周期必须覆盖整个进程
    static int argc = 1;
    static char *argv[] = {App::nameAscii, nullptr};

    if (!qApp)
        QCoreApplication::setApplicationName(App::name());
    App::initializePaths();
    const QString configFile = App::paths().iniFile();
    const auto backendResult = videoBackendFromIni(configFile);
    const BackendChoice requestedChoice = backendResult.value_or(BackendChoice::Auto);

    // N126：日志出口先装配，模式只读一次
    Logging::install(configFile);

    if (!backendResult)
        OXBOW_LOG_WARNING() << "invalid videoBackend value '" << backendResult.error()
                            << "'; using auto";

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

    // QApplication 之后定案：auto 按平台选可用后端（wid 优先）；原生 Wayland 上 wid 落 OpenGL
    const Backend requestedBackend = resolveBackend(requestedChoice);
    if (requestedChoice == BackendChoice::Wid && requestedBackend == Backend::OpenGL)
        OXBOW_LOG_WARNING() << "wid is unavailable on native Wayland; using opengl instead";
    OXBOW_LOG_INFO() << "video backend preference=" << backendChoiceName(requestedChoice)
                     << " resolved=" << backendName(requestedBackend);

    // N164：安全模式命中即让位（return 0 不算失败）：不建窗口、不下发定值、不注册
    // 协议、不起事件线程；已构造的 QApplication 允许残留（DLL 不卸载）
    const QString yieldReason = safeModeShouldYield(handle, configFile);
    if (!yieldReason.isEmpty()) {
        OXBOW_LOG_INFO().noquote()
            << QStringLiteral("safe mode: %1, yielding to mpv").arg(yieldReason);
        return 0;
    }

#ifdef OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER
    // N150：启动清理——删上轮安装器留在插件目录的整个 .oxbow-install/（含 backup /
    // stage / extract 与残留包）。不做跨启动的备份恢复：崩溃在交换窗口里就重装该项；
    // 删不掉的项记日志、不阻断启动，安装器打开时再清一次
    DependencySwap::cleanupTempRoot(App::paths().pluginDir());
#endif

    // N84：启动诊断行，自报版本身份，与 About 对话框同源
    OXBOW_LOG_INFO().noquote() << App::versionInfo();

    installTranslator(configFile);

    // N142：MediaInfo 库在入口预载——GUI 线程、先于任何元数据扫描，此后工作线程对 shim
    // 只剩只读
    {
        QSettings s(configFile, QSettings::IniFormat);
        MediaInfoHelper::preload(s.value(externalToolIniKey(ExternalTool::MediaInfo)).toString(),
                                 App::paths().pluginDir(), App::paths().iniDir());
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

    // 窗口首帧之后再 attach；B17 门控：事件线程在 attach 成功后才起
    constexpr int kAttachDelayMs = 32;
    QTimer startTimer;
    startTimer.setSingleShot(true);
    startTimer.setInterval(kAttachDelayMs);
    QTimer retryTimer;
    retryTimer.setSingleShot(true);
    retryTimer.setInterval(kAttachRetryIntervalMs);
    int startupResult = 0;
    auto tryAttach =
        [&]() {
            const bool attachedNow = window->attachVideoSurface(handle);
            if (!attachedNow && window->videoSurfaceAttachPending()) {
                // 合成 context 尚未建好：不是失败，按同一节拍再问，等多久由平台决定
                retryTimer.start();
                return;
            }
            retryTimer.stop();
            bool attached = attachedNow;
            if (!attached && requestedBackend == Backend::OpenGL) {
                // vo 回滚也失败时 core 停在 vo=libmpv，转 wid 也出不了图像，按致命退出
                const QString voNow = MpvController::propertyString(handle, "vo");
                if (voNow == QLatin1String("libmpv")) {
                    OXBOW_LOG_ERROR()
                        << "OpenGL attach failed with vo left at libmpv; aborting startup";
                } else {
                    OXBOW_LOG_WARNING() << "OpenGL attach failed; falling back to wid";
                    // XWayland 下 wid 仍要 x11egl；VO 尚未建立，此刻设置仍来得及
                    if (Platform::needsX11Egl(Backend::Wid)) {
                        OXBOW_LOG_INFO() << "XWayland session: gpu-context=x11egl for wid fallback";
                        mpv_set_property_string(handle, "gpu-context", "x11egl");
                    }
                    attached = window->replaceVideoSurface(handle);
                }
            }
            if (!attached) {
                OXBOW_LOG_ERROR() << "video surface attach failed";
                window->abortStartup();
                window->hide(); // 窗口留到事件循环返回后销毁：本槽正跑在它身上，不当场 delete
                startupResult = 1;
                QCoreApplication::exit(1);
                return;
            }

            const Backend actualBackend = window->actualVideoBackend();
            mpv_set_property_string(handle, "force-window", "yes");
            OXBOW_LOG_INFO() << "video backend=" << backendName(actualBackend);

            // 首次 mpv_wait_event 解除启动门控，过早调用会在 wid 生效前自建窗口
            controller->startEventThread();

            // N174：事件线程启动后公告就绪
            window->announceScriptReady();
        };
    QObject::connect(&startTimer, &QTimer::timeout, &startTimer, tryAttach);
    QObject::connect(&retryTimer, &QTimer::timeout, &retryTimer, tryAttach);
    startTimer.start();

    // 只由 SHUTDOWN 收口（onMpvShutdown 内 exit()）：抢先返回会与拆核心互等死锁
    QApplication::exec();
    if (startupResult != 0)
        delete window; // 事件循环已停，窗口不再可能是任何槽的宿主
    return startupResult;
}
