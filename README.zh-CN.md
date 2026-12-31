# Oxbow Player

[English](README.md) · **简体中文**

> mpv 的桌面前端，Qt 界面，专注于改善日常使用体验。

## 目录

- [Oxbow Player](#oxbow-player)
  - [目录](#目录)
  - [简介](#简介)
  - [功能特性](#功能特性)
  - [界面截图](#界面截图)
  - [mpv 兼容性](#mpv-兼容性)
  - [安装](#安装)
    - [前置条件](#前置条件)
    - [独立形态](#独立形态)
    - [插件形态](#插件形态)
  - [安装可选的 AI 功能](#安装可选的-ai-功能)
    - [自动安装（仅 Windows）](#自动安装仅-windows)
    - [手动安装](#手动安装)
  - [卸载](#卸载)
  - [从源码构建](#从源码构建)
    - [环境要求](#环境要求)
    - [配置与构建](#配置与构建)
    - [构建选项](#构建选项)
  - [脚本接口](#脚本接口)
  - [名字的由来](#名字的由来)
  - [致谢](#致谢)
  - [开源协议](#开源协议)

## 简介

Oxbow Player 是 Windows / Linux / macOS 上的桌面视频播放器，播放内核为 [mpv](https://mpv.io/)，界面以 Qt 构建。提供两种运行形态：

- **独立形态**：自带 mpv 内核、Qt 与 MediaInfo，下载解压或安装即用，支持 Windows、Linux 与 macOS。
- **插件形态**：以 mpv C 插件的形式运行，把插件目录放进 mpv 的 scripts 目录，之后每次启动 mpv 即为带界面的播放器；插件接口稳定，因此不随 mpv 版本重发，可以随意搭配最新版 mpv 使用。支持 Windows 与 Linux。

Oxbow Player 专注于改善日常使用体验，界面**精简、高效、不打扰**，不做覆盖遮挡式——播放时任何遮挡都是干扰。

![Oxbow Player 主界面](docs/screenshots/zh/main-window.png)

## 功能特性

- **多标签页播放列表**：每个标签页独立选择播放列表来源：
  - 静态（手工编辑的清单）；
  - 本地目录（绑定一个目录，按需刷新以显示最新内容）；
  - WebDAV（浏览服务器上的目录）；
  - 外部（m3u / txt 直播源）；
  - Jellyfin（浏览媒体库）；
  - Emby（浏览媒体库）；
  - Rclone Crypt（rclone `crypt` 加密的目录，文件名与内容边读边解密，只读）；
  - 脚本（由脚本逐层提供条目，与普通持久列表无异）。
- **播放上报**：向媒体服务器回报播放进度与暂停、停止状态。目前支持：
  - Jellyfin
  - Emby
- **续播记忆**：各标签页记录最后播放的条目与播放位置，下次打开从该位置继续。
- **书签与章节**：书签一键添加，与章节一同标记在进度条上，点击即跳转。
- **悬停缩略图**：光标停在进度条上时显示该时刻的画面预览。支持本地文件与 Rclone Crypt；远端源不提供，取帧开销过大。
- **小窗模式**：置顶小窗，等比缩放，靠近屏幕边缘时自动吸附。
- **导航器**：类似 Photoshop 的导航器，以视口矩形示意当前可见范围，支持点击跳转、拖拽平移、滚轮缩放。
- **字幕浏览器**：浏览当前使用的字幕轨，双击跳转到选中句。
- **AI 字幕生成**：从当前音轨生成字幕，支持本地语音识别与逐句翻译，结果自动缓存。
- **滤镜编辑器**：音频 / 视频滤镜逐条增删，改动即时生效。
- **音量曲线**：可将音量映射切换为与 MPC-HC 一致的二次曲线，代替 mpv 默认的三次曲线，低音量下的响度更高。
- **mpv 键位编辑器**：以可视化方式查看与编辑 `input.conf`。
- **截图**：复制到剪贴板，或保存为文件。
- **自定义工具**：把常用 mpv 命令放入菜单栏，也支持 mpv 脚本菜单。
- **任务栏进度与覆盖图标**（仅 Windows）：在任务栏中显示当前播放进度及状态。

## 界面截图

|  |  |
| --- | --- |
| ![导航器与进度条缩略图](docs/screenshots/zh/navigator-thumbnail.png) | ![快速切换轨道](docs/screenshots/zh/track-switch.png) |
| ![设置与播放列表配置](docs/screenshots/zh/settings.png) | ![mpv 键位编辑器](docs/screenshots/zh/key-bindings.png) |
| ![字幕浏览器](docs/screenshots/zh/subtitle-browser.png) | ![AI 字幕生成](docs/screenshots/zh/ai-subtitles.png) |

## mpv 兼容性

以下约定适用于插件形态：Oxbow Player 以插件形式运行在 mpv 中，需要与其他插件共存，同时保留 mpv 自身的操作习惯。独立形态自带 mpv 内核，只读取自己的配置目录（`mpv.conf`、`input.conf` 与 `scripts/` 均不与系统 mpv 共用），也没有安全模式。

- **主动避让，不争渲染窗口**：加载时先检查输出是否已被占用——`wid` 已赋值（用户通过 `--wid` 指定了宿主，或其他插件先行接管），或 `vo` 为 `libmpv`（另一 render API 宿主）——命中即在任何初始化之前退出，避免两套输出互相覆盖。
- **键盘透传**：插件认领的快捷键由自身处理；未认领的按键交还给 mpv，因此 `input.conf` 中的自定义绑定与 mpv 默认键位照常生效。mpv 内置控制台或 uosc 菜单打开期间，键盘输入全部交还 mpv，包括输入法文本。
- **鼠标透传（默认关）**：默认由插件处理鼠标事件；在设置中开启「向 mpv 转发鼠标事件」后，视频区鼠标事件交还 mpv，`input.conf` 中的鼠标绑定随之生效，插件内置鼠标动作与全屏浮窗让位。
- **支持脚本菜单（默认关）**：在设置中开启「在工具菜单中显示 mpv menu-data」后，读取 mpv 的 `menu-data` 属性，把脚本提供的上下文菜单渲染进「工具」菜单。
- **安全模式（默认关）**：开启后，若 mpv 以插件接管不了的形态启动——非 GUI 运行、命令行给出窗口、控制或视频输出类选项、存在 IPC 服务——插件在启动期主动让位。环境变量 `OXBOW_SAFE_MODE` 可在启动时覆盖该设置。

完整的兼容性说明——插件支持哪些 mpv 特性与属性、哪些窗口属性无法生效、安全模式如何影响加载——见 [docs/mpv-compatibility.md](docs/mpv-compatibility.md)。

## 安装

### 前置条件

**系统要求**：

- Windows 10（1809+）及以上
- macOS、Linux 无具体要求，仅在 Ubuntu 26.04、Arch Linux、macOS 26 上实测

也可[从源码构建](#从源码构建)，不受发布包的系统版本限制。

**插件形态要求**：

- Windows 与 Linux；macOS 不支持插件形态
- [mpv](https://mpv.io/) 0.39 及以上
- Linux 依赖系统 Qt 6.8 及以上运行库，启用 Rclone Crypt 时另需系统 libsodium 与 OpenSSL
- Linux 媒体元数据补全依赖系统 `libmediainfo`；缺失时该功能不可用，其余功能不受影响

### 独立形态

下载最新预编译包：<https://github.com/wzv5/oxbow-player/releases/latest>。各平台的独立包：

- **Windows**
  - 通过 [Scoop](https://scoop.sh) 安装：

    ```powershell
    scoop bucket add wzv5 https://github.com/wzv5/ScoopBucket
    scoop install wzv5/oxbow-player
    ```

    配置与可选依赖落在 `$dir\portable_config`，由 Scoop 在更新时保留。
  - `oxbow-windows-x64-setup.exe`：安装器。配置与可选依赖落 `%LOCALAPPDATA%\oxbow-player`。
  - `oxbow-windows-x64-portable.7z`：便携包。解压即用，配置与可选依赖落包内 `portable_config\`；需要文件关联时运行目录内的 `oxbow-register.bat`。
- **macOS**
  - `oxbow-macos-arm64.zip`（Apple 芯片）与 `oxbow-macos-x64.zip`（Intel）：双击解压得到 `Oxbow Player.app`，拖入「应用程序」即可。包未公证（ad-hoc 签名），首次启动会被 Gatekeeper 拦截一次，右键「打开」或点「仍要打开」。配置与可选依赖落 `~/.config/oxbow-player/`。
- **Linux**
  - `oxbow-linux-x64.AppImage`：单文件，`chmod +x` 后双击或直接运行。需要 glibc ≥ 2.43（Ubuntu 26.04 及以后）；其他发行版可从[源码构建](#从源码构建)。配置与可选依赖落 `$XDG_CONFIG_HOME/oxbow-player/`（缺省 `~/.config/oxbow-player/`）。

独立形态的 `oxbow.ini`、`mpv.conf`、`input.conf` 与 `scripts/` 都取自自己的配置目录，与系统 mpv 的配置互不影响。

### 插件形态

插件是 mpv 脚本目录下的一个文件夹，支持 Windows 与 Linux。

- **Windows**：下载 `oxbow-windows-x64-plugin.7z`，把解压出的 `oxbow/` 放进 mpv 的脚本目录——便携版 mpv 为 `<mpv>/portable_config/scripts/oxbow/`，安装版为 `%APPDATA%/mpv/scripts/oxbow/`。发布包只有一个插件文件与可选的媒体信息库：

```text
scripts/oxbow/
├── main.dll        # 插件本体，一个文件就够
└── MediaInfo.dll   # 可选，启用媒体元数据补全
```

- **Linux**：下载 `oxbow-linux-x64-plugin.tar.gz`（带 Rclone Crypt 后端）或 `oxbow-linux-x64-plugin-no-rclone-crypt.tar.gz`（不含该后端，无 libsodium / OpenSSL 依赖），把解压出的 `oxbow/` 放进 `~/.config/mpv/scripts/oxbow/`（或与 `mpv.conf` 同级的 `scripts/oxbow/`）：

```text
~/.config/mpv/scripts/oxbow/
└── main.so         # 整个插件即此文件
```

## 安装可选的 AI 功能

AI 字幕生成会用到 FFmpeg、whisper.cpp、llama.cpp 与模型，这些程序和模型不随任何形态分发，按需安装。

### 自动安装（仅 Windows）

通过 帮助 → 安装可选依赖… 打开安装向导，勾选想要安装的组件。

![可选依赖安装向导](docs/screenshots/zh/dependency-installer.png)

### 手动安装

ffmpeg、whisper-cli、llama-server 支持从 PATH 调用；不放在 PATH 时，按下面的布局放进 ini 目录（即 `oxbow.ini` 所在目录：插件形态为 `scripts/oxbow/`，独立形态为各自的配置目录，Windows 便携包为 `portable_config/`），模型始终放在 `model/` 下，文件名不要改：

```text
<ini 目录>/
├── ffmpeg.exe
├── whisper.cpp/
│   └── whisper-cli.exe        # 连同同目录的 DLL
├── llama.cpp/
│   └── llama-server.exe       # 连同同目录的 DLL
└── model/
    ├── ggml-large-v3-turbo.bin
    ├── ggml-silero-v6.2.0.bin
    └── Hy-MT3-1.8B-Q8_0.gguf
```

| 组件 | 放置位置 | 来源 |
| --- | --- | --- |
| FFmpeg | `ffmpeg.exe` | [gyan.dev](https://www.gyan.dev/ffmpeg/builds/) 的 essentials 构建，取 `bin/ffmpeg.exe` |
| whisper.cpp | `whisper.cpp/` | [发布页](https://github.com/ggerganov/whisper.cpp/releases) |
| Whisper 模型 | `model/ggml-large-v3-turbo.bin`、`model/ggml-silero-v6.2.0.bin` | [hf-mirror](https://hf-mirror.com/ggerganov/whisper.cpp)（主模型）、[hf-mirror](https://hf-mirror.com/ggml-org/whisper-vad)（VAD） |
| llama.cpp | `llama.cpp/` | [发布页](https://github.com/ggml-org/llama.cpp/releases) |
| Hy-MT3 模型 | `model/Hy-MT3-1.8B-Q8_0.gguf` | [ModelScope](https://www.modelscope.cn/models/Tencent-Hunyuan/Hy-MT3-1.8B-GGUF)、[hf-mirror](https://hf-mirror.com/tencent/Hy-MT3-1.8B-GGUF) |

- 不启用翻译，或翻译走自定义端点时，`llama.cpp/` 与 Hy-MT3 模型可以不装。
- 语音识别改用自定义命令时，whisper.cpp 与识别模型可以不装。
- FFmpeg 也可在 设置 → 外部工具 里显式指定。
- 放好后，打开 播放 → 字幕 → 声音生成字幕…，对话框会自检并列出缺什么。

上表以 Windows 为例；Linux / macOS 上使用相同的目录布局和程序名，只是不带 `.exe` 后缀，程序由系统包管理器或对应的官方构建提供；模型文件名相同。

## 卸载

- **独立形态**
  - Windows 安装器：在「设置 → 应用」或开始菜单中卸载；卸载时可选择一并删除配置目录 `%LOCALAPPDATA%\oxbow-player`。
  - Windows 便携包：删除解压目录即完成卸载（配置文件在包内 `portable_config\`）；若注册过文件关联，先运行 `oxbow-unregister.bat`。
  - Linux AppImage：删除 AppImage 文件；配置文件位于 `$XDG_CONFIG_HOME/oxbow-player/`（缺省 `~/.config/oxbow-player/`），按需手动删除。
  - macOS：删除 `Oxbow Player.app`；配置文件位于 `~/.config/oxbow-player/`，按需手动删除。
- **插件形态**：删除 `scripts/oxbow/` 目录即完成卸载。全部设置与书签保存在目录内的 `oxbow.ini` 中，随目录一并删除；不写注册表，不改动系统目录，mpv 本身不受影响。

## 从源码构建

### 环境要求

- 支持 C++23 的工具链
- CMake
- Ninja
- Qt 6.8 及以上
- 仅 Linux：X11 开发头文件

可选依赖：

- libsodium（仅 Rclone Crypt 后端需要）：Windows 下解压官方预编译包，将其根目录经 `-DLIBSODIUM_ROOT` 传入；Linux / macOS 由系统包管理器提供
- OpenSSL（仅 Linux / macOS，仅 Rclone Crypt 后端需要）
- libmediainfo（仅运行时需要，不参与构建）：缺失时媒体元数据补全不可用

以 `-DOXBOW_WITH_RCLONE_CRYPT=OFF` 关闭 Rclone Crypt 后端时，libsodium 与 OpenSSL 均不需要。

### 配置与构建

Windows：

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DQt6_ROOT="D:/Qt/6.12.1/msvc2022_64" -DLIBSODIUM_ROOT="D:/path/to/libsodium"
cmake --build build
```

- `Qt6_ROOT` 指向本机 Qt 安装目录。
- `LIBSODIUM_ROOT`（Windows 且 Rclone Crypt 后端开启时必填）指向解压后的 libsodium 预编译包根目录，其下须有 `include/sodium.h` 与 `x64/<Debug|Release>/<v143>/<static|dynamic>/libsodium.lib`。配 `-DOXBOW_WITH_RCLONE_CRYPT=OFF` 时该变量不被读取。
- 构建产物为：
  - `oxbow.exe`（独立宿主）
  - `oxbow_console.com`（独立宿主的控制台版本）
  - `oxbowcore.dll`（核心）
  - `loader.dll`（插件形态的加载器）
  - `oxbowiconlib.dll`（文件关联图标库，仅 Windows）
- 插件形态按 `OXBOW_STATIC` 决定部署方式：
  - `OFF`（默认）：把 `loader.dll` 改名为 `main.dll`，`oxbowcore.dll` 原样复制，同时把 Qt 运行库复制进插件目录。
  - `ON`：把 `oxbowcore.dll` 改名为 `main.dll`，仅需这一个文件，不需要 `loader.dll`。

Linux / macOS：

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Linux 构建产物为 `oxbow`（独立宿主）与 `oxbowcore.so`（核心）。插件形态需把 `oxbowcore.so` 改名为 `main.so`。

macOS 构建产物为 `build/oxbow.app`；自包含包由 `scripts/macos_bundle.py` 组装成 `Oxbow Player.app`。

### 构建选项

| 选项 | 默认 | 说明 |
| --- | --- | --- |
| `OXBOW_STATIC` | `OFF` | 静态链接 Qt 与加密依赖（libsodium）。减小体积、加快启动，建议开启——需要静态版 Qt 与预编译包中的静态 libsodium。**仅 Windows。** 自动部署只拷核心并改名为 `main.dll`，加载壳照常构建但不部署。 |
| `OXBOW_WITH_RCLONE_CRYPT` | `ON` | 是否构建 Rclone Crypt 后端（rclone `crypt` 加密目录的只读提供者）。置 `OFF` 时整条撤除：不再查找 libsodium 与 OpenSSL，也不需要 `LIBSODIUM_ROOT`。 |
| `OXBOW_BUILD_TESTS` | `OFF` | 构建单元测试可执行文件。 |
| `MPV_BIN_DIR` | *（空）* | mpv.exe 所在目录；设置后启用构建后自动部署。**仅 Windows**——Linux 只产出文件。 |

## 脚本接口

Oxbow Player 与脚本之间走 mpv 自己的消息通道 `script-message` 系列。脚本用 `mp.commandv("script-message-to", "oxbow", ...)` 发给插件，插件用 `oxbow-<协议>:<事件>` 回投。目前提供以下协议：

- **script-action**：把脚本动作挂到控制栏。自定义工具的命令写 `@<id>` 即绑定该动作；点击时执行 mpv 命令或回调脚本，按钮图标、tooltip 以及勾选、禁用、隐藏状态都由脚本在运行期维护。
- **context-menu**：脚本交出 JSON 菜单，由插件在光标处弹出。条目可执行 mpv 命令或回调脚本，支持子菜单、分割线、勾选与禁用。
- **script-playlist**：由脚本提供播放列表内容。新建一个脚本列表，在其设置页绑定列表 id，注册该 id 的脚本便逐层回送容器与条目。它与普通持久列表无异——排序、续播、书签和标签顺序照常生效。

小窗状态另有公开镜像：mpv 属性 `user-data/oxbow/mini-window`。读它可知当前是否处于小窗，写入不同的布尔值即切换。

- 完整文档：[docs/script-interface.md](docs/script-interface.md)
- 示例脚本：
  - [track-picker.lua](example/scripts/track-picker.lua)
  - [bilibili-popular.lua](example/scripts/bilibili-popular.lua)

## 名字的由来

这个项目最初只是为了测试 Ox Alpha (GLM 5.3 Flash) 的能力而建——测完发现能力非常强，索性一路做成了播放器。名字里留下了这头牛：oxbow 本义是牛轭上的 U 形弓板，套在牛颈上、把牛的力气接到犁上的那个部件——mpv 是埋头拉车的牛，Oxbow Player 就是那副轭。

## 致谢

- [mpv](https://mpv.io/)——播放内核
- [Qt](https://www.qt.io/)——应用框架
- [MediaInfo](https://mediaarea.net/en/MediaInfo)——可选的媒体元数据
- [libsodium](https://libsodium.org/) · [OpenSSL](https://www.openssl.org/)——Rclone Crypt 后端的加密原语
- [Google Material Symbols](https://fonts.google.com/icons)——内置图标字体（Apache-2.0）

## 开源协议

[GNU 通用公共许可证第 3 版或更新版本](LICENSE)
