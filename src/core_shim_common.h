#pragma once

// shim 与核心共用的取根与失败码契约（N218）：两模块各编一份，故不得引入 Qt 与 mpv，
// 纯头的纯净性是硬约束。

#include <cstdlib>
#include <filesystem>

#if defined(_WIN32)
#include <shlobj.h>
#include <windows.h>
#endif

namespace App::Common {

// 独立宿主入口的失败码：三档配置目录候选全不可用，由 shim 收口报错、核心不另记日志
inline constexpr int kErrorConfigUnavailable = 2;

// 外部 ASCII 身份：配置目录落点与错误框标题；部署目录名等既成字面不随它走
inline constexpr char kExternalName[] = "oxbow-player";

// 应用身份 AUMID（N239），与 macOS 的 MACOSX_BUNDLE_GUI_IDENTIFIER 同串，两处同改
inline constexpr wchar_t kAppUserModelId[] = L"io.github.wzv5.oxbow-player";

// 平台用户配置目录：Windows 取 FOLDERID_LocalAppData，POSIX / macOS 走 XDG_CONFIG_HOME，
// 未设置或为空才回落 $HOME/.config；根取不到返回空 path
inline std::filesystem::path userConfigDir() {
#if defined(_WIN32)
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
        return {};
    std::filesystem::path dir = std::filesystem::path(local) / kExternalName;
    CoTaskMemFree(local);
    return dir;
#else
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg)
        return std::filesystem::path(xdg) / kExternalName;
    const char *home = std::getenv("HOME");
    if (home && *home)
        return std::filesystem::path(home) / ".config" / kExternalName;
    return {};
#endif
}

} // namespace App::Common
