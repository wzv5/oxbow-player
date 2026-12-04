#pragma once

#include <string>
#include <utility>
#include <vector>

// 宿主命令行策略（N139）：只处理 -- 开头的选项串，纯文本规则
namespace Shim {

// --name=value 取原值、--name 视为 yes、--no-name 视为 no；非 -- 开头与空名丢弃
std::vector<std::pair<std::string, std::string>> parseOptions(const std::vector<std::string> &args);

// 只在 init 前有意义、init 后不再重放的选项：前段下发一次，后段跳过。
bool isPreInitOnly(const std::string &name);

// 宿主接管的渲染面两项：wid / force-window 一律不采纳
bool hostOwnsOption(const std::string &name);

// 列表操作后缀（--af-add 一类）：前段不下发，后段走 change-list
bool isListOp(const std::string &name);

// 拆列表操作名：基名（去掉后缀）与 change-list 模式经出参带回，非列表操作返回 false
bool splitListOp(const std::string &name, std::string &base, std::string &mode);

} // namespace Shim
