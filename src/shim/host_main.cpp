// 独立宿主（N139）：三平台共用一份入口，平台差异只有模块加载 API、自身路径与命令行编码。
// 本文件不链 Qt 与 libmpv，mpv 调用全走动态查址；client.h 只借签名与常量（decltype 取
// 函数指针类型、不直接调用），不产生到 libmpv 的导入。
// 命令行分流、选项解析与分类在 ShimOptions，这里只处理平台侧与 mpv 生命周期。

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define _WIN32_WINNT 0x0A00
#include <windows.h>

// shellapi / shlobj / shobjidl 依赖 windows.h 先就位，故另起一块，不让 clang-format 按名重排
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h> // SetCurrentProcessExplicitAppUserModelID（N239）
#else
#include <dlfcn.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

#if defined(_WIN32)
// Windows 专属：名字清单代填核心 pfn_* 槽；POSIX 靠全局作用域解析
#include "mpv_sym_names.h"
#endif

#include "ShimOptions.h"
#include "core_shim_common.h"

#include <mpv/client.h>

// —— mpv API 签名：取 client.h 的声明，签名随上游漂移在编译期即暴露 ——

using MpvCreateFn = decltype(&mpv_create);
using MpvInitFn = decltype(&mpv_initialize);
using MpvSetOptionStringFn = decltype(&mpv_set_option_string);
using MpvSetPropertyStringFn = decltype(&mpv_set_property_string);
using MpvGetPropertyFn = decltype(&mpv_get_property);
using MpvCommandFn = decltype(&mpv_command);
using MpvTerminateFn = decltype(&mpv_terminate_destroy);
using MpvCreateClientFn = decltype(&mpv_create_client);
using MpvClientNameFn = decltype(&mpv_client_name);
using MpvDestroyFn = decltype(&mpv_destroy);
// 启动文件随入口交给核心，开流时机归核心
using EntryFn = int (*)(mpv_handle *, int, const char *const *);

// 从 1 起、每增一项宿主能力加 1；核心只判有无，值仅用于日志诊断
constexpr int kShimVersion = 2;

#if defined(_WIN32)
#define OXBOW_SHIM_EXPORT __declspec(dllexport)
#else
#define OXBOW_SHIM_EXPORT __attribute__((visibility("default")))
#endif
#if defined(__clang__) || defined(__GNUC__)
// 被剥掉就是探针永远为假、副本接管、宿主静默退出
#define OXBOW_SHIM_KEEP __attribute__((used))
#else
#define OXBOW_SHIM_KEEP
#endif

extern "C" OXBOW_SHIM_EXPORT OXBOW_SHIM_KEEP int oxbow_shim_version(void) { return kShimVersion; }

// —— 模块加载与符号查找的平台收口 ——

// loader 原文：POSIX 取 dlerror、Windows 取错误码；两者都只在下一次调用前有效，
// 调用方须在失败后立刻取，中间不插别的 API
static std::string loaderError() {
#if defined(_WIN32)
    const DWORD code = GetLastError(); // 只报码，不翻译成文案
    return code ? ": win32 error " + std::to_string(code) : std::string();
#else
    const char *err = dlerror(); // 取用即清掉这条错误
    return err && *err ? std::string(": ") + err : std::string();
#endif
}

#if defined(_WIN32)
using LibHandle = HMODULE;
// 显式旗标整表替换默认搜索序，system32 必须在列否则系统依赖不可解析（N214）
static LibHandle loadModule(const wchar_t *name) {
    return LoadLibraryExW(name, nullptr,
                          LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}
static void *lookupSymbol(LibHandle lib, const char *name) {
    return reinterpret_cast<void *>(GetProcAddress(lib, name));
}

using AssocFn = int (*)(int);

// 关联诊断写 stdout：GUI 镜像无控制台落点时自然丢弃。不走 fail() 的 MessageBox——安装器只看
// 退出码，弹模态框会把安装卡死（N231）
static void writeAssocError(const std::string &message) {
    const std::string line = "[oxbow] error: " + message + "\n";
    fwrite(line.data(), 1, line.size(), stdout);
    fflush(stdout);
}

// 注册开关的落点（N212）：只加载核心调 oxbow_assoc，libmpv 与 pfn_* 槽都不碰、不建 mpv
// 句柄——关联不该要求播放栈可用
static int runAssoc(bool unregister) {
    const LibHandle core = loadModule(L"oxbowcore.dll");
    if (!core) {
        const std::string detail = loaderError(); // 紧接失败点取 GetLastError
        writeAssocError("failed to load oxbowcore.dll" + detail);
        return 1;
    }
    const auto assoc = reinterpret_cast<AssocFn>(lookupSymbol(core, "oxbow_assoc"));
    if (!assoc) {
        const std::string detail = loaderError();
        writeAssocError("oxbowcore.dll does not export oxbow_assoc" + detail);
        return 1;
    }
    return assoc(unregister ? 1 : 0);
}
#else
using LibHandle = void *;
static LibHandle loadModule(const char *name, int flags) { return dlopen(name, flags); }
static void *lookupSymbol(LibHandle lib, const char *name) { return dlsym(lib, name); }
#endif

// 核心必需而 shim 不用的名字：加载核心前先查，缺席即指名报错；其余名字缺席落 null 槽，
// 由核心入口校验
constexpr const char *const kCoreRequiredMpvSymbols[] = {
    "mpv_set_property",          "mpv_observe_property", "mpv_wait_event",
    "mpv_render_context_create", "mpv_stream_cb_add_ro",
};

// —— 自身路径 ——

static std::filesystem::path exePath() {
#if defined(_WIN32)
    std::wstring buf(MAX_PATH, L'\0');
    DWORD len = 0;
    while ((len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()))) ==
           buf.size())
        buf.resize(buf.size() * 2);
    buf.resize(len);
    return std::filesystem::path(std::move(buf));
#elif defined(__APPLE__)
    uint32_t size = 0;
    if (_NSGetExecutablePath(nullptr, &size) != 0) {
        std::vector<char> buf(size);
        if (_NSGetExecutablePath(buf.data(), &size) == 0)
            return std::filesystem::path(buf.data());
    }
    return {};
#else
    char buf[4096];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0)
        return {};
    buf[n] = '\0';
    return std::filesystem::path(buf);
#endif
}

static std::filesystem::path exeDir() {
    const std::filesystem::path p = exePath();
    return p.empty() ? std::filesystem::path() : p.parent_path();
}

// —— 编码收口：mpv 选项值与路径串一律 UTF-8 ——

#if defined(_WIN32)
// 都显式给长度，不用 len=-1：那会把结尾 NUL 算进返回值，串里多一枚尾随 \0，逐项比较时
// 静默错配（pitfalls）
static std::string utf8(const wchar_t *w) {
    if (!w)
        return {};
    const int len = static_cast<int>(std::wcslen(w));
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, out.data(), n, nullptr, nullptr);
    return out;
}
static std::string utf8(const std::filesystem::path &p) { return utf8(p.native().c_str()); }
static std::wstring wide(const std::string &s) {
    const int len = static_cast<int>(s.size());
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), len, nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), len, out.data(), n);
    return out;
}
#else
static std::string utf8(const std::filesystem::path &p) {
    return p.string(); // POSIX 路径原生即 UTF-8 口径
}
#endif

// —— 错误出口 ——

static int fail(const std::string &message) {
    // 前缀是内部名：与核心 Constants.h 的 App::nameInternal 同值，两处同改
    // UTF-8 字节直写 stderr，控制台输出码页不是 UTF-8 时非 ASCII 路径会乱码；弹框才是可靠出口
    std::fprintf(stderr, "[oxbow] error: %s\n", message.c_str());
#if defined(_WIN32)
    MessageBoxW(nullptr, wide(message).c_str(), wide(App::Common::kExternalName).c_str(),
                MB_OK | MB_ICONERROR);
#endif
    return 1;
}

// —— 配置目录：exe 同级 portable_config 优先，否则平台用户配置目录 ——

static std::filesystem::path defaultConfigDir() {
    // 自身目录取不到时不做 portable 探测：空目录拼出来是相对路径，会按 CWD 找到不该找的目录
    const std::filesystem::path exe = exeDir();
    if (!exe.empty()) {
        const std::filesystem::path portable = exe / "portable_config";
        if (std::filesystem::is_directory(portable))
            return portable;
    }
    // 与核心末档取根同一实现（N218）
    return App::Common::userConfigDir();
}

// —— 主流程 ——

// 形态判据单点（N217）：控制台镜像与 POSIX 宿主有终端通路，Windows GUI 镜像没有
constexpr bool consoleHost() {
#if defined(OXBOW_CONSOLE_HOST) || !defined(_WIN32)
    return true;
#else
    return false;
#endif
}

static int runHost(const std::vector<std::string> &rawArgs) {
    // 分流上移到最前（N212）：注册开关从选项表认领，命中即只加载核心调注册入口退出，
    // 后面的 libmpv 加载、mpv 句柄与配置目录探测 / 建目录都不发生；其余参数沿用同一份结果
    const Shim::LaunchArgs args = Shim::splitArgs(rawArgs);
#if defined(_WIN32)
    if (const Shim::AssocAction action = Shim::assocAction(args); action != Shim::AssocAction::None)
        return runAssoc(action == Shim::AssocAction::Unregister);
#endif

#if defined(_WIN32)
    // 进程 AUMID（N239）：须早于进程内任何窗口，mpv 的隐式 SMTC 窗在 mpv_initialize 内创建
    SetCurrentProcessExplicitAppUserModelID(App::Common::kAppUserModelId);

    // 与加载壳同款：Qt 插件目录与运行库同位时指给 Qt（静态形态无运行库，不设）
#if !defined(OXBOW_STATIC)
    const std::wstring dir = exeDir().wstring();
    SetEnvironmentVariableW(L"QT_PLUGIN_PATH", dir.c_str());
    SetEnvironmentVariableW(L"QT_QPA_PLATFORM_PLUGIN_PATH", (dir + L"\\platforms").c_str());
#endif
#endif

    // POSIX 用 RTLD_GLOBAL 让后装核心的未定义 mpv_* 借 libmpv 解析；bind 模式须显式给：
    // glibc 要求 LAZY / NOW 之一，只给 GLOBAL 会在检索文件之前即 EINVAL，而 dyld 不校验、
    // 缺省按懒绑定，故 mac 侧掩盖了这一处
#if defined(_WIN32)
    const LibHandle libmpv = loadModule(L"libmpv-2.dll");
#elif defined(__APPLE__)
    LibHandle libmpv = loadModule("libmpv.dylib", RTLD_LAZY | RTLD_GLOBAL);
    if (!libmpv)
        libmpv = loadModule("libmpv.2.dylib", RTLD_LAZY | RTLD_GLOBAL); // brew 两种布局的第二候选
#else
    const LibHandle libmpv = loadModule("libmpv.so.2", RTLD_LAZY | RTLD_GLOBAL);
#endif
    if (!libmpv)
        return fail("libmpv not found (libmpv-2.dll / libmpv.so.2 / libmpv.dylib)" + loaderError());

    // shim 用的与核心必需的名字一趟查完，缺任一即指名报错
    std::string missingSymbol;
    const auto require = [&libmpv, &missingSymbol](const char *name) {
        void *fn = lookupSymbol(libmpv, name);
        if (!fn && missingSymbol.empty())
            missingSymbol = name;
        return fn;
    };
    const auto mpvCreate = reinterpret_cast<MpvCreateFn>(require("mpv_create"));
    const auto mpvInit = reinterpret_cast<MpvInitFn>(require("mpv_initialize"));
    const auto mpvSetOption =
        reinterpret_cast<MpvSetOptionStringFn>(require("mpv_set_option_string"));
    const auto mpvSetProperty =
        reinterpret_cast<MpvSetPropertyStringFn>(require("mpv_set_property_string"));
    const auto mpvGetProperty = reinterpret_cast<MpvGetPropertyFn>(require("mpv_get_property"));
    const auto mpvCommand = reinterpret_cast<MpvCommandFn>(require("mpv_command"));
    const auto mpvTerminate = reinterpret_cast<MpvTerminateFn>(require("mpv_terminate_destroy"));
    const auto mpvCreateClient = reinterpret_cast<MpvCreateClientFn>(require("mpv_create_client"));
    const auto mpvClientName = reinterpret_cast<MpvClientNameFn>(require("mpv_client_name"));
    const auto mpvDestroy = reinterpret_cast<MpvDestroyFn>(require("mpv_destroy"));
    for (const char *name : kCoreRequiredMpvSymbols)
        require(name);
    if (!missingSymbol.empty())
        return fail("libmpv is missing required symbol: " + missingSymbol);

    // 核心必须晚于 libmpv 进入全局作用域；RTLD_NOW 让拼错的 mpv_* 在加载期即暴露
#if defined(_WIN32)
    const LibHandle core = loadModule(L"oxbowcore.dll");
#else
    const LibHandle core = loadModule("oxbowcore.so", RTLD_NOW | RTLD_LOCAL);
#endif
    if (!core)
        return fail("oxbowcore not found (oxbowcore.dll / oxbowcore.so)" + loaderError());

    const auto entry = reinterpret_cast<EntryFn>(lookupSymbol(core, "oxbow_entry"));
    if (!entry)
        return fail("oxbowcore does not export oxbow_entry" + loaderError());

#if defined(_WIN32)
    // Windows 专属：按名字清单把 libmpv 的函数地址写进核心 pfn_* 槽；缺席留空，
    // 必需性由核心入口校验
    for (const char *name : kMpvSymNames) {
        void *fn = lookupSymbol(libmpv, name);
        const std::string slotName = std::string("pfn_") + name;
        void **slot = reinterpret_cast<void **>(lookupSymbol(core, slotName.c_str()));
        if (slot && fn)
            memcpy(slot, &fn, sizeof fn);
    }
#endif

    // 选项只能在 init 之前设到主 handle 上；脚本接口按名字寻址，核心随后换到命名 client
    mpv_handle *handle = mpvCreate();
    if (!handle)
        return fail("mpv_create failed");

    // 可被用户配置覆盖的缺省；config-dir 隔离 CLI mpv 的配置目录
    const std::filesystem::path configDir = defaultConfigDir();
    if (configDir.empty()) {
        mpvTerminate(handle);
        return fail("cannot determine config directory (no LOCALAPPDATA / XDG_CONFIG_HOME / HOME)");
    }
    std::error_code fsEc;
    std::filesystem::create_directories(configDir, fsEc); // 已存在时静默成功
    if (fsEc) {
        mpvTerminate(handle);
        return fail("cannot create config directory " + utf8(configDir) + ": " + fsEc.message());
    }
    mpvSetOption(handle, "config", "yes");
    mpvSetOption(handle, "config-dir", utf8(configDir).c_str());
    // 运行档不在 init 前设：pseudo-gui 会带入 builtin-pseudo-gui 钉上 force-window=yes，
    // 而 libmpv 没有脚本启动门控，核心线程会抢在 wid 之前建顶层窗
    mpvSetOption(handle, "input-default-bindings", "yes");
    // [libmpv] 档设 osc=no，而停止态的空闲画面（logo + 拖放提示，N103）由内置 osc 画；
    // 与 CLI 档行为对齐，宿主显式打开
    mpvSetOption(handle, "osc", "yes");
    // [libmpv] 档把 media-controls 钉在 no，独立形态显式归回（N239）
    mpvSetOption(handle, "media-controls", "yes");
    mpvSetOption(handle, "load-console", "yes");
    mpvSetOption(handle, "load-context-menu", "yes");
    // [libmpv] 档关了 terminal 与 input-terminal，控制台形态按缺省归回；用户值仍由下面的遍历覆盖
    if (consoleHost()) {
        mpvSetOption(handle, "terminal", "yes");
        mpvSetOption(handle, "input-terminal", "yes");
    }

    // 前段尽力下发，结果不看——属性型的名字留给后段；配置在 init 内最晚读入
    bool opModeFromArgv = false; // 用户显式给了运行档就不再声明缺省，别盖掉他的选择
    for (const auto &[name, value] : args.options) {
        if (name == "player-operation-mode")
            opModeFromArgv = true;
        // 宿主接管的选项与列表操作不在前段下发
        if (Shim::hostOwnsOption(name))
            continue;
        if (Shim::isListOp(name))
            continue;
        mpvSetOption(handle, name.c_str(), value.c_str());
    }

    // 脚本扫描在此发生：装了插件副本时它先执行、探针让位
    if (mpvInit(handle) != 0) {
        mpvTerminate(handle);
        return fail("mpv_initialize failed");
    }

    // 脚本接口按 client 名寻址：核心要有一个恰好叫 oxbow 的 client。名字被占（同名的
    // scripts 脚本先加载过）时留在主 handle 上，界面照常，只是脚本接口失效——由核心提示
    mpv_handle *coreClient = mpvCreateClient(handle, "oxbow");
    if (coreClient && std::strcmp(mpvClientName(coreClient), "oxbow") == 0) {
        // 主 handle 留着不读事件会被广播事件噎住，此后全走命名 client
        mpvDestroy(handle);
        handle = coreClient;
    } else if (coreClient) {
        mpvDestroy(coreClient); // 名字已被取走时 mpv 只加后缀、不报错
    }

    // 只按属性声明：profile 只在 init 内消费，命令行显式给了就不覆盖
    if (!opModeFromArgv)
        mpvSetProperty(handle, "options/player-operation-mode", "pseudo-gui");

    // 配置里的 force-window 压回 no：只该由核心在 attach 之后设。放在 wid 之前——
    // wid 写入带 UPDATE_VO，此刻不能已有 VO
    mpvSetProperty(handle, "force-window", "no");

    // 配置里的 wid 置回 -1（mpv 的缺省，即无外部窗口）：读回 -1 才算没设过；0 在
    // Windows 会嵌桌面、在 X11 会挂根窗，同样要清
    int64_t wid = -1;
    if (mpvGetProperty(handle, "wid", MPV_FORMAT_INT64, &wid) >= 0 && wid >= 0)
        mpvSetProperty(handle, "wid", "-1");

    // 后段重放：列表操作走 change-list，其余按属性设置
    for (const auto &[name, value] : args.options) {
        if (Shim::hostOwnsOption(name))
            continue; // 宿主接管的项一律不下发
        if (Shim::isPreInitOnly(name))
            continue;
        std::string base, mode;
        if (Shim::splitListOp(name, base, mode)) {
            const char *opValue = std::strcmp(mode.c_str(), "clr") == 0 ? "" : value.c_str();
            const char *cmd[] = {"change-list", base.c_str(), mode.c_str(), opValue, nullptr};
            mpvCommand(handle, cmd);
            continue;
        }
        mpvSetProperty(handle, name.c_str(), value.c_str());
    }

    std::vector<const char *> filePtrs;
    filePtrs.reserve(args.files.size());
    for (const std::string &file : args.files)
        filePtrs.push_back(file.c_str());

    // 返回后无论结果都收尾，退出码照抄
    const int rc = entry(handle, static_cast<int>(filePtrs.size()), filePtrs.data());
    mpvTerminate(handle);
    if (rc == App::Common::kErrorConfigUnavailable)
        return fail("no usable configuration directory available");
    return rc;
}

#if defined(_WIN32)
// 入口只做子系统相关的壳；两个 Windows 镜像都按宽命令行取 argv，再共用 runHost
static std::vector<std::string> commandLineArgs() {
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    if (argv) {
        for (int i = 1; i < argc; ++i)
            args.emplace_back(utf8(argv[i]));
        LocalFree(argv);
    }
    return args;
}

#if defined(OXBOW_CONSOLE_HOST)
int main() { return runHost(commandLineArgs()); }
#else
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) { return runHost(commandLineArgs()); }
#endif
#else
int main(int argc, char **argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i)
        args.emplace_back(argv[i]);
    return runHost(args);
}
#endif
