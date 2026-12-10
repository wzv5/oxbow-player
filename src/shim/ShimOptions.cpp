// 宿主命令行策略（N139）：分流、选项解析、两段下发的分类与列表操作拆分，纯文本规则。

#include "ShimOptions.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace Shim {
namespace {

// 只在 init 前有意义的名字，init 后跳过；其余两段都下发，属性型名字留给后段生效
constexpr const char *const kPreInitOnlyOptions[] = {
    "config",       "config-dir",     "input-conf",  "input-file",
    "load-scripts", "scripts",        "script-opts", "player-operation-mode",
    "terminal",     "input-terminal", "log-file",    "msg-level",
    "idle",
};

// 注册开关两名（N212）：认领动作与接管拦截用的是同一组名字
constexpr const char kRegisterOption[] = "register";
constexpr const char kUnregisterOption[] = "unregister";

// 宿主接管的选项：渲染面两项恒定，注册开关两名常驻——Windows 的 libmpv 里 register 是真
// 选项，流进去会在 init 内触发 mpv 自己的注册；别处没有这两项，拦下即丢弃
constexpr const char *const kHostOwnedOptions[] = {
    "wid",
    "force-window",
    kRegisterOption,
    kUnregisterOption,
};

struct ListOp {
    const char *suffix;
    const char *mode;
};

// 列表操作后缀：命令行 --<list>-add 一类一律转 change-list
constexpr ListOp kListOps[] = {
    {"-add", "add"}, {"-set", "set"},       {"-append", "append"}, {"-pre", "pre"},
    {"-clr", "clr"}, {"-remove", "remove"}, {"-toggle", "toggle"},
};

const ListOp *matchListOp(const std::string &name) {
    for (const ListOp &op : kListOps) {
        const size_t len = std::strlen(op.suffix);
        if (name.size() > len && name.compare(name.size() - len, len, op.suffix) == 0)
            return &op;
    }
    return nullptr;
}

} // namespace

LaunchArgs splitArgs(const std::vector<std::string> &rawArgs) {
    LaunchArgs out;
    std::vector<std::string> optionStrings;
    bool filesOnly = false;
    for (const std::string &a : rawArgs) {
        if (!filesOnly && a == "--") {
            filesOnly = true;
            continue;
        }
        // 不判存在性、不筛后缀：- 不在磁盘上也没有后缀，打不打得开由核心处理
        if (!filesOnly && a.rfind("--", 0) == 0)
            optionStrings.push_back(a);
        else
            out.files.push_back(a);
    }
    out.options = parseOptions(optionStrings);
    return out;
}

std::vector<std::pair<std::string, std::string>>
parseOptions(const std::vector<std::string> &args) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const std::string &a : args) {
        if (a.rfind("--", 0) != 0)
            continue;
        std::string name = a.substr(2);
        std::string value;
        const size_t eq = name.find('=');
        if (eq != std::string::npos) {
            value = name.substr(eq + 1);
            name = name.substr(0, eq);
        } else {
            value = "yes";
        }
        if (name.rfind("no-", 0) == 0) {
            name = name.substr(3);
            value = "no";
        }
        if (name.empty())
            continue;
        out.emplace_back(std::move(name), std::move(value));
    }
    return out;
}

AssocAction assocAction(const LaunchArgs &args) {
    for (const auto &[name, value] : args.options) {
        if (value != "yes")
            continue;
        if (name == kRegisterOption)
            return AssocAction::Register;
        if (name == kUnregisterOption)
            return AssocAction::Unregister;
    }
    return AssocAction::None;
}

bool isPreInitOnly(const std::string &name) {
    return std::find(std::begin(kPreInitOnlyOptions), std::end(kPreInitOnlyOptions), name) !=
           std::end(kPreInitOnlyOptions);
}

bool hostOwnsOption(const std::string &name) {
    return std::find(std::begin(kHostOwnedOptions), std::end(kHostOwnedOptions), name) !=
           std::end(kHostOwnedOptions);
}

bool isListOp(const std::string &name) { return matchListOp(name) != nullptr; }

bool splitListOp(const std::string &name, std::string &base, std::string &mode) {
    const ListOp *op = matchListOp(name);
    if (!op)
        return false;
    base = name.substr(0, name.size() - std::strlen(op->suffix));
    mode = op->mode;
    return true;
}

} // namespace Shim
