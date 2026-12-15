#pragma once

#include "pch.h"

namespace App {

// 进程级路径事实（N147）：核心插件目录与 oxbow.ini 落点的唯一出口。入口
// initializePaths 一次算定，先于一切线程出生，此后任意线程只读；不做惰性补算。
// 未初始化即取用属编程错误：Debug 断言，Release 返回空值。
class AppPaths {
  public:
    const QString &pluginDir() const; // 核心模块所在目录；反查失败照填空串
    const QString &iniFile() const;   // oxbow.ini 绝对路径（写探针选定，初始化成功即非空）
    const QString &iniDir() const;    // iniFile 的父目录

  private:
    friend bool initializePaths(const QString &hostIniDir);
    friend const AppPaths &paths();
    static AppPaths &instance();

    bool m_initialized = false;
    QString m_pluginDir;
    QString m_iniFile;
    QString m_iniDir;
};

// 空串表示没有可采用的宿主配置目录，走原有判定（N202）；返回 false 表示三档候选
// 全不可用（N218）
bool initializePaths(const QString &hostIniDir = QString());
const AppPaths &paths();

// 目录形态插件是 <脚本目录>/<名>/main.<ext>，末段由 mpv 的 mp_load_script 拼 main.%s；
// macOS 无插件形态（N196），不做形状判定（N218）
bool isPluginLayout(const QString &modulePath);

} // namespace App
