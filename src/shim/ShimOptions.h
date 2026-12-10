#pragma once

#include <string>
#include <utility>
#include <vector>

// 宿主命令行策略（N139）：-- 开头的选项串解析与分流，纯文本规则
namespace Shim {

struct LaunchArgs {
    std::vector<std::pair<std::string, std::string>> options;
    std::vector<std::string> files;
};

// 分流宿主命令行（N211）：-- 之前按前缀分选项与文件；整参数等于 -- 即终止，
// 之后一律进文件表（含空串与 -），-- 自身不进任何一张表。
// 宿主自己要认的开关只从 options 表取，不得回扫原始参数另判前缀——两套判据并存时
// `-- --x` 会被一边当文件、一边当开关
LaunchArgs splitArgs(const std::vector<std::string> &rawArgs);

// --name=value 取原值、--name 视为 yes、--no-name 视为 no；非 -- 开头与空名丢弃
std::vector<std::pair<std::string, std::string>> parseOptions(const std::vector<std::string> &args);

// 注册开关认领结果（N212）：None 之外的动作只有 Windows 有落点（加载核心调 oxbow_assoc）
enum class AssocAction { None, Register, Unregister };

// 从选项表认领注册开关（N212）：第一个 register / unregister 且值为 yes 的名字构成动作；
// 值为 no（--no-register、--register=no）只是未设置，不构成动作也不拦住扫描——与 mpv 的
// OPT_BOOL 语义同构。两动作并存时选项表中先出现的生效
AssocAction assocAction(const LaunchArgs &args);

// 只在 init 前有意义、init 后不再重放的选项：前段下发一次，后段跳过。
bool isPreInitOnly(const std::string &name);

// 宿主接管的选项：渲染面两项（wid / force-window）与注册开关（register / unregister）
// 一律不进 libmpv 的下发段——后两名全平台拦下，Windows 的 libmpv 里 register 是真选项，
// 流进去会在 init 内触发 mpv 自己的注册（N212）
bool hostOwnsOption(const std::string &name);

// 列表操作后缀（--af-add 一类）：前段不下发，后段走 change-list
bool isListOp(const std::string &name);

// 拆列表操作名：基名（去掉后缀）与 change-list 模式经出参带回，非列表操作返回 false
bool splitListOp(const std::string &name, std::string &base, std::string &mode);

} // namespace Shim
