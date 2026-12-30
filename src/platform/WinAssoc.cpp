// 文件关联唯一实现（N212）。一个扩展名一个 ProgID，文件图标才挂得上 ProgID 的 DefaultIcon；
// 关联不要求播放栈可用，本 TU 因此不碰任何 mpv 符号。注册的根键与快捷方式范围按 isAdmin()
// 进程令牌选定；提权反注册清 HKLM 与 HKCU 两套键及两范围快捷方式，未提权反注册只清 HKCU 与
// 用户快捷方式，HKLM 残留仅告警（N242）。Windows 8 起 UserChoice 带哈希校验，程序化设默认
// 关联做不通，落到「打开方式」可选项即上限。
// N239 起同 TU 承载开始菜单快捷方式身份：媒体浮层按 AUMID 命中带
// System.AppUserModel.ID 属性的快捷方式，不写 AppUserModelId 注册表键。

#include "pch.h"

#include "Constants.h" // App::defaultMediaExtensions

#include <mpv/client.h> // MPV_EXPORT

#include <propkey.h>
#include <propsys.h>

namespace {

constexpr wchar_t kProgIdPrefix[] = L"OxbowPlayer.";
constexpr wchar_t kAppKeyName[] = L"Software\\Classes\\Applications\\oxbow.exe";
constexpr wchar_t kClientsKeyName[] = L"Software\\Clients\\Media\\OxbowPlayer";
constexpr wchar_t kClassesRoot[] = L"Software\\Classes\\";
constexpr wchar_t kRegisteredApplications[] = L"Software\\RegisteredApplications";

// 资源 ID 契约（N212）：scripts/gen_icons.ps1 写死同值，两处必须同改。逐扩展名 ID =
// kIconIdBase + defaultMediaExtensions() 的序号，kDefaultIconId 给不带后缀那枚用
constexpr int kDefaultIconId = 100;
constexpr int kIconIdBase = 101;

// mpv 语义的 is_admin：提权才写 HKLM 与公共开始菜单
bool isAdmin() {
    PSID sid = nullptr;
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
    bool admin = false;
    if (AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid)) {
        BOOL member = FALSE;
        if (CheckTokenMembership(nullptr, sid, &member) && member)
            admin = true;
        FreeSid(sid);
    }
    return admin;
}

const wchar_t *rootName(HKEY root) { return root == HKEY_LOCAL_MACHINE ? L"HKLM" : L"HKCU"; }

// 关联诊断统一写 stdout：真控制台用宽字符直写避开代码页乱码，重定向写 UTF-8 并即时 flush。
// 不接 Logging（它写 stderr 且带 OutputDebugString），GUI 宿主无控制台时 stdout 自然丢弃（N231）
void writeLogLine(const std::wstring &text) {
    std::wstring line = L"[oxbow] " + text;
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (out && out != INVALID_HANDLE_VALUE && GetConsoleMode(out, &mode)) {
        line += L"\r\n";
        WriteConsoleW(out, line.c_str(), static_cast<DWORD>(line.size()), nullptr, nullptr);
        return;
    }
    const int len = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len > 0) {
        std::string utf8(static_cast<size_t>(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), utf8.data(),
                            len, nullptr, nullptr);
        fwrite(utf8.data(), 1, utf8.size(), stdout);
    }
    fputc('\n', stdout);
    fflush(stdout);
}

// 按需扩容：关联命令串写死绝对路径，长路径部署不能截断
std::filesystem::path selfPath() {
    std::wstring buf(MAX_PATH, L'\0');
    DWORD len = 0;
    while ((len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()))) ==
           buf.size())
        buf.resize(buf.size() * 2);
    buf.resize(len);
    return {std::move(buf)};
}

// ——开始菜单快捷方式身份（N239）——

// System.AppUserModel.ID：INIT 宏就地初始化，不引 propsys 导入库
constexpr PROPERTYKEY kAppUserModelIdKey = INIT_PKEY_AppUserModel_ID;

std::filesystem::path shortcutPath(bool common) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(common ? FOLDERID_CommonPrograms : FOLDERID_Programs, 0,
                                    nullptr, &raw)))
        return {};
    std::filesystem::path dir = std::filesystem::path(raw) / (App::name().toStdWString() + L".lnk");
    CoTaskMemFree(raw);
    return dir;
}

// 创建 / 覆盖带 AUMID 属性的快捷方式
bool writeShortcut(const std::filesystem::path &lnk, const std::filesystem::path &target) {
    if (lnk.empty()) {
        writeLogLine(L"Failed to resolve start menu folder");
        return false;
    }

    // 调用方未初始化 COM：SUCCEEDED 才配对反初始化，RPC_E_CHANGED_MODE 照用、不配对
    bool comOwned = false;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(co)) {
        comOwned = true;
    } else if (co != RPC_E_CHANGED_MODE) {
        writeLogLine(L"Failed to initialize COM (error " + std::to_wstring(co) + L")");
        return false;
    }

    IShellLinkW *link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&link))) ||
        !link) {
        if (comOwned)
            CoUninitialize();
        writeLogLine(L"Failed to create shell link object");
        return false;
    }

    bool ok = SUCCEEDED(link->SetPath(target.c_str()));

    if (ok) {
        IPropertyStore *store = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store))) && store) {
            PROPVARIANT value;
            PropVariantInit(&value);
            value.vt = VT_LPWSTR;
            value.pwszVal = const_cast<PWSTR>(App::Common::kAppUserModelId);
            // 属性先 Commit 再落盘：只 Save 不提交，壳不认身份
            ok =
                SUCCEEDED(store->SetValue(kAppUserModelIdKey, value)) && SUCCEEDED(store->Commit());
            store->Release();
        } else {
            ok = false;
        }
    }

    if (ok) {
        IPersistFile *persist = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&persist))) && persist) {
            ok = SUCCEEDED(persist->Save(lnk.c_str(), TRUE));
            persist->Release();
        } else {
            ok = false;
        }
    }

    link->Release();
    if (comOwned)
        CoUninitialize();

    if (!ok)
        writeLogLine(L"Failed to write shortcut: " + lnk.wstring());
    return ok;
}

// 删除指定快捷方式；文件或父路径不存在视同成功
bool deleteShortcut(const std::filesystem::path &lnk) {
    if (lnk.empty()) {
        writeLogLine(L"Failed to resolve start menu folder");
        return false;
    }
    if (DeleteFileW(lnk.c_str()))
        return true;
    const DWORD err = GetLastError();
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
        return true;
    writeLogLine(L"Failed to delete shortcut: " + lnk.wstring() + L" (error " +
                 std::to_wstring(err) + L")");
    return false;
}

bool writeValue(HKEY root, const wchar_t *subKey, const wchar_t *name, DWORD type, const void *data,
                DWORD size) {
    HKEY key = nullptr;
    const LSTATUS createStatus = RegCreateKeyExW(root, subKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                                                 KEY_WRITE, nullptr, &key, nullptr);
    if (createStatus != ERROR_SUCCESS) {
        writeLogLine(L"Failed to create registry key: " + std::wstring(rootName(root)) + L"\\" +
                     subKey + L" (error " + std::to_wstring(createStatus) + L")");
        return false;
    }
    const LSTATUS status =
        RegSetValueExW(key, name, 0, type, static_cast<const BYTE *>(data), size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        writeLogLine(L"Failed to set registry value: " + std::wstring(rootName(root)) + L"\\" +
                     subKey + L"\\" + (name ? name : L"(Default)") + L" (error " +
                     std::to_wstring(status) + L")");
        return false;
    }
    return true;
}

bool writeString(HKEY root, const std::wstring &subKey, const wchar_t *name,
                 const std::wstring &value) {
    return writeValue(root, subKey.c_str(), name, REG_SZ, value.c_str(),
                      static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

bool writeDword(HKEY root, const std::wstring &subKey, const wchar_t *name, DWORD value) {
    return writeValue(root, subKey.c_str(), name, REG_DWORD, &value, sizeof(value));
}

// 幂等：缺键或父键缺失不算失败，已删净的环境再卸一次照样成功
bool deleteTree(HKEY root, const wchar_t *subKey) {
    const LSTATUS status = RegDeleteTreeW(root, subKey);
    if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
        return true;
    writeLogLine(L"Failed to delete registry key: " + std::wstring(rootName(root)) + L"\\" +
                 subKey + L" (error " + std::to_wstring(status) + L")");
    return false;
}

bool deleteValue(HKEY root, const wchar_t *subKey, const wchar_t *name) {
    const LSTATUS status = RegDeleteKeyValueW(root, subKey, name);
    if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
        return true;
    writeLogLine(L"Failed to delete registry value: " + std::wstring(rootName(root)) + L"\\" +
                 subKey + L"\\" + name + L" (error " + std::to_wstring(status) + L")");
    return false;
}

// 注册与反注册共用同一套 ProgID 拼法
std::wstring progIdOf(const QString &ext) {
    return std::wstring(kProgIdPrefix) + ext.toStdWString();
}

// 一步失败立刻收手：半套键面（部分类型换了图标、部分没有）比整套缺失更难收，整轮作废后
// 由调用方按反注册清掉
bool writeKeys(HKEY root, const std::filesystem::path &exe) {
    const std::wstring exeQuoted = L'"' + exe.wstring() + L'"';
    // 命令串带 -- 终止符（N211）：文件名以 -- 开头也不会被当成选项吞掉
    const std::wstring command = exeQuoted + L" -- \"%L\"";

    // 图标库存在性只判一次；缺席退回 exe 第一枚——开发期从构建目录直接 --register 也有
    // 像样的图标
    std::error_code ec;
    const std::filesystem::path iconLib = exe.parent_path() / L"oxbowiconlib.dll";
    const bool haveLib = std::filesystem::is_regular_file(iconLib, ec);
    const std::wstring iconQuoted = L'"' + (haveLib ? iconLib : exe).wstring() + L'"';
    const auto iconRef = [&](int id) {
        return iconQuoted + (haveLib ? L",-" + std::to_wstring(id) : L",0");
    };

    const std::wstring appShellKey = std::wstring(kAppKeyName) + L"\\shell";
    const std::wstring appCommandKey = appShellKey + L"\\open\\command";
    const std::wstring appDefaultIconKey = std::wstring(kAppKeyName) + L"\\DefaultIcon";
    const std::wstring supportedTypesKey = std::wstring(kAppKeyName) + L"\\SupportedTypes";
    const std::wstring capabilitiesKey = std::wstring(kClientsKeyName) + L"\\Capabilities";
    const std::wstring fileAssociationsKey = capabilitiesKey + L"\\FileAssociations";

    const std::wstring displayName = App::name().toStdWString();

    int id = kIconIdBase;
    for (const QString &ext : App::defaultMediaExtensions()) {
        const std::wstring progId = progIdOf(ext);
        const std::wstring progIdKey = std::wstring(kClassesRoot) + progId;
        const std::wstring progIdShell = progIdKey + L"\\shell";
        const std::wstring dotted = L"." + ext.toStdWString();
        const std::wstring typeName = displayName + L" " + ext.toUpper().toStdWString();

        if (!writeString(root, progIdKey, nullptr, typeName) ||
            !writeString(root, progIdKey, L"FriendlyTypeName", typeName) ||
            !writeDword(root, progIdKey, L"EditFlags", FTA_OpenIsSafe) ||
            // DefaultIcon 必须是子键，图标写它的默认值：写成 ProgID 键上的同名值 shell 不读，
            // 图标退回打开命令里的 exe
            !writeString(root, progIdKey + L"\\DefaultIcon", nullptr, iconRef(id)) ||
            !writeString(root, progIdShell, nullptr, L"open") ||
            !writeString(root, progIdShell + L"\\open\\command", nullptr, command) ||
            !writeString(root, supportedTypesKey, dotted.c_str(), L"") ||
            !writeString(root, fileAssociationsKey, dotted.c_str(), progId))
            return false;
        ++id;
    }

    return writeString(root, kAppKeyName, L"FriendlyAppName", displayName) &&
           writeString(root, appDefaultIconKey, nullptr, iconRef(kDefaultIconId)) &&
           writeString(root, appShellKey, nullptr, L"open") &&
           writeString(root, appCommandKey, nullptr, command) &&
           writeString(root, capabilitiesKey, L"ApplicationName", displayName) &&
           writeString(root, capabilitiesKey, L"ApplicationDescription", displayName) &&
           writeString(root, kRegisteredApplications, L"OxbowPlayer", capabilitiesKey);
}

// 逐项删到底，一项失败不停手：停在首个失败项只会留下更多残留
bool deleteKeys(HKEY root) {
    bool ok = true;
    for (const QString &ext : App::defaultMediaExtensions()) {
        if (!deleteTree(root, (std::wstring(kClassesRoot) + progIdOf(ext)).c_str()))
            ok = false;
    }
    if (!deleteTree(root, kAppKeyName))
        ok = false;
    if (!deleteTree(root, kClientsKeyName))
        ok = false;
    if (!deleteValue(root, kRegisteredApplications, L"OxbowPlayer"))
        ok = false;
    return ok;
}

// N242：只读探测系统级注册的代理键；缺键与异常状态都不打错误行，按未确认到残留处理
bool hasMachineRegistration() {
    HKEY key = nullptr;
    const LSTATUS status =
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, kClientsKeyName, 0, KEY_QUERY_VALUE, &key);
    if (status != ERROR_SUCCESS)
        return false;
    RegCloseKey(key);
    return true;
}

bool registerAssoc(bool unregister) {
    const bool admin = isAdmin();
    const HKEY root = admin ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    std::wstring scope = rootName(root);
    if (unregister && admin)
        scope = L"HKLM and HKCU";
    if (unregister)
        writeLogLine(L"Unregistering Oxbow Player file associations (" + scope + L")...");
    else
        writeLogLine(L"Registering Oxbow Player file associations (" + scope + L")...");

    // 打开命令与快捷方式目标恒指 GUI 宿主：经 oxbow.com 注册时进程自路径带 .com，
    // 归一扩展名写 oxbow.exe（N231）
    const std::filesystem::path exe = selfPath().replace_extension(L".exe");

    bool ok = true;
    if (unregister) {
        if (admin) {
            // 提权同时收两范围；结果先各自落地再汇总，任何一项失败都不截断后续清理
            const bool hklmOk = deleteKeys(HKEY_LOCAL_MACHINE);
            const bool hkcuOk = deleteKeys(HKEY_CURRENT_USER);
            const bool commonShortcutOk = deleteShortcut(shortcutPath(true));
            const bool userShortcutOk = deleteShortcut(shortcutPath(false));
            ok = hklmOk && hkcuOk && commonShortcutOk && userShortcutOk;
        } else {
            // 非提权不动 HKLM 与公共快捷方式；HKLM 残留只告警，不影响本轮成功结果
            const bool hkcuOk = deleteKeys(HKEY_CURRENT_USER);
            const bool userShortcutOk = deleteShortcut(shortcutPath(false));
            ok = hkcuOk && userShortcutOk;
            if (hasMachineRegistration()) {
                writeLogLine(L"Warning: file associations for all users (HKLM) still exist. "
                             L"Re-run as administrator to remove them.");
            }
        }
    } else {
        ok = writeKeys(root, exe);
        if (!ok) {
            // 写失败即按反注册清掉这一轮可能落下的键面，退出码照旧报失败
            writeLogLine(L"Cleaning up partially written keys...");
            deleteKeys(root);
        } else {
            // 快捷方式写失败只告警，不撤销键面；只清本轮新建的半成品，
            // 原有 lnk（如安装器创建的那条）保留
            const std::filesystem::path lnk = shortcutPath(admin);
            std::error_code ec;
            const bool lnkExisted = !lnk.empty() && std::filesystem::is_regular_file(lnk, ec);
            if (writeShortcut(lnk, exe)) {
                writeLogLine(L"Start menu shortcut written: " + lnk.wstring());
            } else {
                if (!lnkExisted && !lnk.empty())
                    deleteShortcut(lnk);
                writeLogLine(L"Warning: start menu shortcut not written; SMTC will not show the "
                             L"app name and icon");
            }
        }
    }

    // 不发这个，资源管理器要等下次登录才换图标
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    if (!ok) {
        writeLogLine(unregister ? L"Unregistration failed." : L"Registration failed.");
        return false;
    }
    if (unregister) {
        writeLogLine(L"Oxbow Player file associations unregistered successfully (" + scope + L").");
    } else {
        writeLogLine(L"Oxbow Player file associations registered successfully (" + scope + L").");
        writeLogLine(L"Note: The oxbow binary has not been copied or moved. Please keep it in the "
                     L"current directory.");
        writeLogLine(L"If you move it, simply run oxbow-register.bat again to re-register.");
    }
    return true;
}

} // namespace

extern "C" MPV_EXPORT int oxbow_assoc(int unregister) {
    return registerAssoc(unregister != 0) ? 0 : 1;
}
