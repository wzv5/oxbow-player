#pragma once

#include "pch.h"

// N225：解析口径单点——设置目录 fallback、启动读取与运行期读取共用，避免同一配置
// 在不同时机得出不同档位。macOS 无「打开新窗口」档（文件关联打开由系统交给运行中的
// 实例，不允许新起进程），newWindow 值按平台默认处理。
namespace MultiOpen {

enum class Mode {
    NewWindow,
    ReplaceAndPlay,
    AppendToDefault,
};

inline constexpr char kIniKey[] = "multipleOpen";

Mode platformDefault();

Mode parse(const QString &iniValue);

QString iniName(Mode mode);

inline bool participatesInIpc(Mode mode) { return mode != Mode::NewWindow; }

} // namespace MultiOpen
