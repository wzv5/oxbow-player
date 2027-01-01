cmake_minimum_required(VERSION 3.16)
project(oxbow-player VERSION 0.1.10 LANGUAGES CXX)

# 用于打包脚本（N210）
file(WRITE "${CMAKE_BINARY_DIR}/oxbow-version.txt" "${PROJECT_VERSION}\n")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# 其他平台一律 configure 期报错，免得平台不显影、静默按某一档编下去
if(WIN32)
    set(OXBOW_PLATFORM win)
elseif(APPLE)
    set(OXBOW_PLATFORM mac)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(OXBOW_PLATFORM linux)
else()
    message(FATAL_ERROR "oxbow: unsupported platform (Windows / macOS / Linux only)")
endif()

# macOS 的 Cocoa 呈现面是 Objective-C++
if(OXBOW_PLATFORM STREQUAL "mac")
    enable_language(OBJCXX)
endif()

# ---------------------------------------------------------------------------
# 选项
# ---------------------------------------------------------------------------
option(OXBOW_BUILD_TESTS "Build Qt Test unit tests for oxbow" OFF)
option(OXBOW_STATIC "Link Qt and crypto dependencies statically (skip windeployqt at deploy time)" OFF)
# 整条特性可关：关掉即不找 libsodium / OpenSSL，相关源一概不入列
option(OXBOW_WITH_RCLONE_CRYPT "Build the rclone crypt backend (read-only encrypted local folder)" ON)
option(OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER
       "Build the graphical installer for optional external dependencies (Windows only)" ON)
option(OXBOW_WINTRACE "Build the window-trace recorder and scenario driver (test aid)" OFF)

set(MPV_BIN_DIR "" CACHE PATH "Directory of mpv.exe (Windows only); when set, deploy automatically after each build")

# 静态 Qt 只限 Windows。运行库收紧刻意只看 OXBOW_STATIC：clang（MSVC ABI、GNU 前端）
# 下 CMake 的 MSVC 判定为假，加 MSVC 限定会让静态 Qt 的 Release 插件对象
# （_ITERATOR_DEBUG_LEVEL=0）与 Debug 对象（=2）在链接期 failifmismatch
if(OXBOW_STATIC)
    if(NOT OXBOW_PLATFORM STREQUAL "win")
        message(FATAL_ERROR "OXBOW_STATIC is Windows-only")
    endif()
    set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
endif()

# 源码按 UTF-8 解析；其余编译器默认如此
if(MSVC)
    add_compile_options(/utf-8)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# ---------------------------------------------------------------------------
# 依赖
# ---------------------------------------------------------------------------
find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets LinguistTools Concurrent Network OpenGLWidgets Svg)
find_package(Threads REQUIRED)

# rclone crypt：libsodium 的查找与 SODIUM_STATIC 宏都在 cmake/FindSodium.cmake 与
# Sodium::Sodium 的 INTERFACE 面上，这里只找依赖，源编排落在核心目标处
set(OXBOW_RCLONE_CRYPT_DEPLOY_DLL OFF)
if(OXBOW_WITH_RCLONE_CRYPT)
    if(OXBOW_STATIC)
        set(SODIUM_LINKAGE "static" CACHE STRING "" FORCE)
    else()
        set(SODIUM_LINKAGE "dynamic" CACHE STRING "" FORCE)
    endif()
    find_package(Sodium REQUIRED)
    if(NOT OXBOW_PLATFORM STREQUAL "win")
        find_package(OpenSSL REQUIRED)
    endif()
    if(OXBOW_PLATFORM STREQUAL "win" AND Sodium_LINKAGE STREQUAL "dynamic")
        set(OXBOW_RCLONE_CRYPT_DEPLOY_DLL ON)
    endif()
endif()

if(OXBOW_PLATFORM STREQUAL "linux")
    find_package(Qt6 6.8 REQUIRED COMPONENTS DBus)
    find_package(X11 REQUIRED COMPONENTS xcb)
endif()

if(OXBOW_PLATFORM STREQUAL "mac")
    find_library(OXBOW_APPKIT_FRAMEWORK AppKit REQUIRED)
    find_library(OXBOW_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    find_library(OXBOW_IOKIT_FRAMEWORK IOKit REQUIRED)
endif()

if(OXBOW_PLATFORM STREQUAL "win" AND NOT OXBOW_STATIC)
    find_program(WINDEPLOYQT_EXE windeployqt HINTS "${Qt6_DIR}/../../../bin")
    if(NOT WINDEPLOYQT_EXE)
        message(FATAL_ERROR "windeployqt not found: make sure CMAKE_PREFIX_PATH points to the Qt installation (windeployqt lives in its bin)")
    endif()
endif()

# ---------------------------------------------------------------------------
# 生成物
# ---------------------------------------------------------------------------
set(OXBOW_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")

# 构建期重算版本身份（短 hash[-dirty] + UTC 构建时刻）。custom target 刻意不给 OUTPUT：
# 每次构建都重算 hash，正是要的语义；configure_file 内容不变则不重写，故 hash 不变不重编。
# 失败路径一律落 unknown、绝不 FATAL_ERROR——无 .git 的源码包必须能构建
# -D 值不加引号（裸路径）：Windows 下 Ninja 经 cmd.exe 执行，\" 转义会被 MSVC 式参数解析
# 吃成字面引号；含空格路径不受支持
add_custom_target(oxbow_revision
    COMMAND ${CMAKE_COMMAND}
        -DOXBOW_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -DOXBOW_VERSION_STRING=${PROJECT_VERSION}
        -DOXBOW_REVISION_TEMPLATE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/revision.h.in
        -DOXBOW_REVISION_OUTPUT=${OXBOW_GENERATED_DIR}/revision.h
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/OxbowRevision.cmake
    BYPRODUCTS "${OXBOW_GENERATED_DIR}/revision.h"
    COMMENT "Recompute version identity and generate revision.h"
    VERBATIM)

# cplugin 符号转发表：扫 mpv/ 头目录生成，消费者只有加载壳与宿主，核心不读生成物、
# 不挂依赖，可脱离壳独立构建
if(OXBOW_PLATFORM STREQUAL "win")
    file(GLOB _mpv_headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mpv/*.h")
    add_custom_command(
        OUTPUT "${OXBOW_GENERATED_DIR}/mpv_cplugin_syms.h"
               "${OXBOW_GENERATED_DIR}/mpv_sym_names.h"
        COMMAND ${CMAKE_COMMAND}
            -DMPV_HEADER_DIR=${CMAKE_CURRENT_SOURCE_DIR}/mpv
            -DMPV_SYM_LIST_OUTPUT=${OXBOW_GENERATED_DIR}/mpv_cplugin_syms.h
            -DMPV_SYM_NAMES_OUTPUT=${OXBOW_GENERATED_DIR}/mpv_sym_names.h
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenMpvSymList.cmake
        DEPENDS ${_mpv_headers} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenMpvSymList.cmake
        COMMENT "Scan mpv headers and generate cplugin symbol forwarding table"
        VERBATIM)
    add_custom_target(oxbow_mpv_syms DEPENDS "${OXBOW_GENERATED_DIR}/mpv_cplugin_syms.h"
                                            "${OXBOW_GENERATED_DIR}/mpv_sym_names.h")
endif()

# ---------------------------------------------------------------------------
# 加载壳 loader.dll（仅 Windows）：纯 Win32、无 Qt，把插件目录加进 DLL 搜索路径、
# 再加载核心；部署时改名 main.dll
# ---------------------------------------------------------------------------
if(OXBOW_PLATFORM STREQUAL "win")
    add_library(oxbow_loader MODULE src/loader/loader.cpp)
    set_target_properties(oxbow_loader PROPERTIES PREFIX "" OUTPUT_NAME "loader")
    target_include_directories(oxbow_loader PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                                    "${OXBOW_GENERATED_DIR}")
    add_dependencies(oxbow_loader oxbow_mpv_syms)
    # 静态形态下核心已含 Qt 插件，壳不设 Qt 插件环境变量（与 loader.cpp 的守卫成对）
    if(OXBOW_STATIC)
        target_compile_definitions(oxbow_loader PRIVATE OXBOW_STATIC)
    endif()
endif()

# ---------------------------------------------------------------------------
# 独立宿主：同一份 shim 源码按子系统出两个镜像（N217），三平台都编，不链 Qt 与
# libmpv（mpv 调用走动态查址）。公共部分由 oxbow_add_host 一次装齐，形态项由
# 调用方追加；Windows 出 GUI oxbow.exe 与控制台 oxbow.com，POSIX 只出 oxbow
# ---------------------------------------------------------------------------
function(oxbow_add_host target)
    add_executable(${target}
        src/shim/host_main.cpp
        src/shim/ShimOptions.cpp
        src/shim/ShimOptions.h)
    target_link_libraries(${target} PRIVATE Threads::Threads)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                                 ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(OXBOW_PLATFORM STREQUAL "win")
        # 程序图标资源（N212）：rc 按 .rc 所在目录解析相对引用，../../ 落到仓根 icon/
        target_sources(${target} PRIVATE src/shim/oxbow.rc)
        target_include_directories(${target} PRIVATE "${OXBOW_GENERATED_DIR}")
        add_dependencies(${target} oxbow_mpv_syms)
        # 清单声明 DPI、UTF-8 代码页、longPathAware 等进程级设置；LINK_DEPENDS 让清单改动也触发重链
        set(_oxbow_manifest "${CMAKE_CURRENT_SOURCE_DIR}/src/shim/oxbow.exe.manifest")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${_oxbow_manifest}")
        if(MSVC)
            target_link_options(${target} PRIVATE /manifest:embed
                "/manifestinput:${_oxbow_manifest}")
        else()
            target_link_options(${target} PRIVATE "-Wl,/manifest:embed"
                "-Wl,/manifestinput:${_oxbow_manifest}")
        endif()
    endif()
    if(OXBOW_STATIC)
        target_compile_definitions(${target} PRIVATE OXBOW_STATIC)
    endif()
endfunction()

oxbow_add_host(oxbow)

if(OXBOW_PLATFORM STREQUAL "win")
    set_target_properties(oxbow PROPERTIES WIN32_EXECUTABLE TRUE)
    oxbow_add_host(oxbow_console)
    # 构建名 oxbow_console.com 跟目标名：导入库与 PDB 都按产物基名推导，与 GUI 镜像同基名
    # 会抢写同一份文件；发布名 oxbow.com 由出包脚本改名（N217）
    set_target_properties(oxbow_console PROPERTIES SUFFIX ".com")
    target_compile_definitions(oxbow_console PRIVATE OXBOW_CONSOLE_HOST)
elseif(OXBOW_PLATFORM STREQUAL "mac")
    # 宿主 rpath 解析同位核心与 libmpv 前缀；-export_dynamic 只在 LTO 下保活探针符号
    set_target_properties(oxbow PROPERTIES
        BUILD_RPATH "@executable_path;/opt/local/lib;/opt/homebrew/lib;/usr/local/lib"
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/OxbowInfo.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Oxbow Player"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.wzv5.oxbow-player"
        # 信息清单里 CFBundleVersion / CFBundleGetInfoString 取这两个属性，不给值即展开成
        # 空串（Launch Services 对空版本号会挑刺），版本一律跟 project()
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_INFO_STRING "Oxbow Player ${PROJECT_VERSION}"
        MACOSX_BUNDLE_EXECUTABLE_NAME "oxbow")
    target_link_options(oxbow PRIVATE "-Wl,-export_dynamic,-headerpad_max_install_names")
elseif(OXBOW_PLATFORM STREQUAL "linux")
    # 宿主与核心同位即可运行；探针符号单点导出，不用 -rdynamic
    set_target_properties(oxbow PROPERTIES BUILD_RPATH "\$ORIGIN")
    target_link_options(oxbow PRIVATE "-Wl,--export-dynamic-symbol=oxbow_shim_version")
endif()

# ---------------------------------------------------------------------------
# 关联图标库 oxbowiconlib（仅 Windows，N212）：纯资源 DLL，文件类型图标按资源 ID 从这里取；
# /NOENTRY /NODEFAULTLIB 免入口与运行库
# ---------------------------------------------------------------------------
if(OXBOW_PLATFORM STREQUAL "win")
    add_library(oxbowiconlib MODULE icon/assoc/assoc_icons.rc)
    set_target_properties(oxbowiconlib PROPERTIES PREFIX "" OUTPUT_NAME "oxbowiconlib")
    if(MSVC)
        target_link_options(oxbowiconlib PRIVATE /NOENTRY /NODEFAULTLIB)
    else()
        target_link_options(oxbowiconlib PRIVATE "-Wl,/NOENTRY" "-Wl,/NODEFAULTLIB")
    endif()
endif()

# ---------------------------------------------------------------------------
# 插件核心 oxbowcore：源清单按 src/ 下的目录分组，组内按路径字母序
# ---------------------------------------------------------------------------
add_library(oxbowcore MODULE
    src/ActionManager.cpp
    src/ActionManager.h
    src/AppPaths.cpp
    src/AppPaths.h
    src/BookmarkManager.cpp
    src/BookmarkManager.h
    src/Constants.h
    src/CustomToolManager.cpp
    src/CustomToolManager.h
    src/ExternalTool.cpp
    src/ExternalTool.h
    src/HttpClient.cpp
    src/HttpClient.h
    src/Logging.cpp
    src/Logging.h
    src/MainWindow.cpp
    src/MainWindow.h
    src/MediaInfoHelper.cpp
    src/MediaInfoHelper.h
    src/ServiceRegistry.h
    src/SubtitleExtractor.cpp
    src/SubtitleExtractor.h
    src/TraversalPolicy.h
    src/UpdateChecker.cpp
    src/UpdateChecker.h
    src/Util.cpp
    src/Util.h
    src/Version.cpp
    src/Version.h
    src/VideoBackend.h
    src/WindowStateHost.h
    src/core_shim_common.h
    src/plugin.cpp

    src/platform/FrameBackend.cpp
    src/platform/FrameBackend.h
    src/platform/FrameBackendFactory.h
    src/platform/PlatformUtil.h
    src/platform/ScreensaverInhibitor.h

    src/mpvbridge/InputConf.cpp
    src/mpvbridge/InputConf.h
    src/mpvbridge/MpvApiPort.h
    src/mpvbridge/MpvConf.cpp
    src/mpvbridge/MpvConf.h
    src/mpvbridge/MpvController.cpp
    src/mpvbridge/MpvController.h
    src/mpvbridge/MpvKeyName.cpp
    src/mpvbridge/MpvKeyName.h
    src/mpvbridge/ScriptMessageBus.cpp
    src/mpvbridge/ScriptMessageBus.h
    src/mpvbridge/ScriptVersionHost.cpp
    src/mpvbridge/ScriptVersionHost.h

    src/streams/ByteStream.h
    src/streams/FileByteStream.cpp
    src/streams/FileByteStream.h
    src/streams/HttpByteStream.cpp
    src/streams/HttpByteStream.h
    src/streams/StreamEndpoint.h
    src/streams/StreamRangeServer.cpp
    src/streams/StreamRangeServer.h
    src/streams/StreamRelay.cpp
    src/streams/StreamRelay.h
    src/streams/StreamTransit.cpp
    src/streams/StreamTransit.h

    src/entities/EmbyEntity.h
    src/entities/HttpEntity.h
    src/entities/JellyfinEntity.h
    src/entities/LocalFileEntity.h
    src/entities/PlaylistEntity.cpp
    src/entities/PlaylistEntity.h
    src/entities/StdinEntity.h
    src/entities/UnknownEntity.h

    src/providers/DirProvider.cpp
    src/providers/DirProvider.h
    src/providers/EmbyProvider.cpp
    src/providers/EmbyProvider.h
    src/providers/ExternalProvider.cpp
    src/providers/ExternalProvider.h
    src/providers/JellyfinProvider.cpp
    src/providers/JellyfinProvider.h
    src/providers/PlaylistProvider.cpp
    src/providers/PlaylistProvider.h
    src/providers/ProviderCatalog.cpp
    src/providers/ProviderCatalog.h
    src/providers/ProviderSettingsPage.cpp
    src/providers/ProviderSettingsPage.h
    src/providers/ScriptListProvider.cpp
    src/providers/ScriptListProvider.h
    src/providers/StaticProvider.cpp
    src/providers/StaticProvider.h
    src/providers/WebDavProvider.cpp
    src/providers/WebDavProvider.h

    src/playlist/Playlist.cpp
    src/playlist/Playlist.h
    src/playlist/PlaylistDelegate.cpp
    src/playlist/PlaylistDelegate.h
    src/playlist/PlaylistFile.cpp
    src/playlist/PlaylistFile.h
    src/playlist/PlaylistListView.cpp
    src/playlist/PlaylistListView.h
    src/playlist/PlaylistMovePlan.h
    src/playlist/PlaylistRegistry.cpp
    src/playlist/PlaylistRegistry.h
    src/playlist/PlaylistWidget.cpp
    src/playlist/PlaylistWidget.h
    src/playlist/ScriptListChannel.cpp
    src/playlist/ScriptListChannel.h
    src/playlist/ScriptListHost.cpp
    src/playlist/ScriptListHost.h
    src/playlist/ScriptListSpec.cpp
    src/playlist/ScriptListSpec.h

    src/playbackreport/PlaybackReportDriver.cpp
    src/playbackreport/PlaybackReportDriver.h
    src/playbackreport/PlaybackReporter.h
    src/playbackreport/PlaybackReporterRegistry.cpp
    src/playbackreport/PlaybackReporterRegistry.h
    src/playbackreport/PlaybackSnapshot.cpp
    src/playbackreport/PlaybackSnapshot.h
    src/playbackreport/ReporterSwitchCatalog.cpp
    src/playbackreport/ReporterSwitchCatalog.h

    src/singleinstance/InstanceChannel.cpp
    src/singleinstance/InstanceChannel.h
    src/singleinstance/MultiOpenMode.cpp
    src/singleinstance/MultiOpenMode.h

    src/ui/AboutDialog.cpp
    src/ui/AboutDialog.h
    src/ui/AiSubtitleDialog.cpp
    src/ui/AiSubtitleDialog.h
    src/ui/AppearanceManager.cpp
    src/ui/AppearanceManager.h
    src/ui/BookmarkEditorDialog.cpp
    src/ui/BookmarkEditorDialog.h
    src/ui/CacheStatusOsd.cpp
    src/ui/CacheStatusOsd.h
    src/ui/ChapterSlider.cpp
    src/ui/ChapterSlider.h
    src/ui/ControlBarButton.cpp
    src/ui/ControlBarButton.h
    src/ui/CustomToolListDialog.cpp
    src/ui/CustomToolListDialog.h
    src/ui/ExtensionFilterEdit.cpp
    src/ui/ExtensionFilterEdit.h
    src/ui/ExternalToolPathCombo.cpp
    src/ui/ExternalToolPathCombo.h
    src/ui/FilterListWidget.cpp
    src/ui/FilterListWidget.h
    src/ui/FrameMetrics.h
    src/ui/GlVideoSurface.cpp
    src/ui/GlVideoSurface.h
    src/ui/IconBrowserDialog.cpp
    src/ui/IconBrowserDialog.h
    src/ui/ListSettingsDialog.cpp
    src/ui/ListSettingsDialog.h
    src/ui/LoadingOverlay.cpp
    src/ui/LoadingOverlay.h
    src/ui/MaterialIconCatalog.cpp
    src/ui/MaterialIconCatalog.h
    src/ui/MenuSpec.h
    src/ui/MiniAspectTracker.h
    src/ui/MpvBindingDialog.cpp
    src/ui/MpvBindingDialog.h
    src/ui/NavigatorPanel.cpp
    src/ui/NavigatorPanel.h
    src/ui/OpenUrlDialog.cpp
    src/ui/OpenUrlDialog.h
    src/ui/OsdController.cpp
    src/ui/OsdController.h
    src/ui/PlaylistPropertiesDialog.cpp
    src/ui/PlaylistPropertiesDialog.h
    src/ui/ScriptActionHost.cpp
    src/ui/ScriptActionHost.h
    src/ui/ScriptActionSpec.cpp
    src/ui/ScriptActionSpec.h
    src/ui/ScriptMenuHost.cpp
    src/ui/ScriptMenuHost.h
    src/ui/ScriptMenuSpec.cpp
    src/ui/ScriptMenuSpec.h
    src/ui/SettingsDialog.cpp
    src/ui/SettingsDialog.h
    src/ui/ShortcutsDialog.cpp
    src/ui/ShortcutsDialog.h
    src/ui/SubtitleBrowserDialog.cpp
    src/ui/SubtitleBrowserDialog.h
    src/ui/ThemedIconEngine.cpp
    src/ui/ThemedIconEngine.h
    src/ui/ThumbWindow.cpp
    src/ui/ThumbWindow.h
    src/ui/UpdateDialog.cpp
    src/ui/UpdateDialog.h
    src/ui/VideoSurface.cpp
    src/ui/VideoSurface.h
    src/ui/WindowPlacementState.h
    src/ui/WindowTitleBar.cpp
    src/ui/WindowTitleBar.h

    src/thumb/ThumbEngine.cpp
    src/thumb/ThumbEngine.h
    src/thumb/ThumbSessionCoordinator.cpp
    src/thumb/ThumbSessionCoordinator.h

    src/ai/AiSubtitleCatalog.cpp
    src/ai/AiSubtitleCatalog.h
    src/ai/AiSubtitleJob.cpp
    src/ai/AiSubtitleJob.h
    src/ai/AiTranslator.cpp
    src/ai/AiTranslator.h
    src/ai/LocalLlmServer.cpp
    src/ai/LocalLlmServer.h
    src/ai/SrtAssembler.cpp
    src/ai/SrtAssembler.h
)

# mpv/client.h 在仓库内；src 入包含路径供子目录源单元解析 pch.h 与根头。跨目录 include
# 一律写相对 src/ 的路径限定名，同目录用裸名
target_include_directories(oxbowcore PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                              ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(oxbowcore PRIVATE "${OXBOW_GENERATED_DIR}")
add_dependencies(oxbowcore oxbow_revision)
target_precompile_headers(oxbowcore PRIVATE src/pch.h)

# svg 图标引擎（iconengines）自身导入 QtSvg，需保证 QtSvg 在导入表内，否则 Windows 动态链接 Qt 时加载失败
target_link_libraries(oxbowcore PRIVATE
    Qt6::Widgets Qt6::Concurrent Qt6::Network Qt6::OpenGLWidgets Qt6::Svg)

# macOS 的 mpv 没有 wid 实现，wid 呈现面只编 Windows / Linux
if(NOT OXBOW_PLATFORM STREQUAL "mac")
    target_sources(oxbowcore PRIVATE
        src/ui/WidVideoSurface.cpp
        src/ui/WidVideoSurface.h
    )
endif()

# 不链接 libmpv，符号由 mpv 在加载时解析。不要定义 MPV_ENABLE_DEPRECATED=0：内置 client.h
# 的动态符号段无条件引用已弃用的 mpv_get_wakeup_pipe。动态符号表是 Windows 专属机制
# （PE 无全局符号概念）；Linux 走 ELF 标准机制，插件保留 mpv_* 未定义符号由宿主解析
if(OXBOW_PLATFORM STREQUAL "win")
    target_compile_definitions(oxbowcore PRIVATE MPV_CPLUGIN_DYNAMIC_SYM)
endif()

# MediaInfoDLL shim 以 UNICODE/_UNICODE 选宽窄字符 API；全平台显式定义，Linux 缺定义会落成
# char 口径，宽字面量实参的重载解析随即失配
target_compile_definitions(oxbowcore PRIVATE UNICODE _UNICODE)

if(OXBOW_STATIC)
    target_compile_definitions(oxbowcore PRIVATE OXBOW_STATIC)
endif()

# 整块随 OXBOW_WITH_RCLONE_CRYPT；宏同时是 ProviderCatalog / PlaylistEntity 接入点的判据
if(OXBOW_WITH_RCLONE_CRYPT)
    # 纯算法层不依赖 Qt / mpv，单独住 src/rclonecrypt/；源清单只在此处写一遍，
    # oxbowcore 与 oxbow_testlib 共用
    set(OXBOW_RCLONE_CRYPT_SOURCES
        src/entities/RcloneCryptEntity.h
        src/providers/RcloneCryptProvider.cpp
        src/providers/RcloneCryptProvider.h
        src/rclonecrypt/RcloneCrypt.cpp
        src/rclonecrypt/RcloneCrypt.h
        src/rclonecrypt/RcloneCryptAes.cpp
        src/rclonecrypt/RcloneCryptAes.h
        src/streams/RcloneCryptByteStream.cpp
        src/streams/RcloneCryptByteStream.h
    )
    # AES 后端按平台分文件，构建条件即唯一权威：源内再叠守卫会把编译错降级成链接期未定义符号
    if(OXBOW_PLATFORM STREQUAL "win")
        set(OXBOW_RCLONE_CRYPT_PLATFORM_SOURCES src/rclonecrypt/rclonecrypt_aes_cng.cpp)
        set(OXBOW_RCLONE_CRYPT_PLATFORM_LIBS bcrypt)
    else()
        set(OXBOW_RCLONE_CRYPT_PLATFORM_SOURCES src/rclonecrypt/rclonecrypt_aes_openssl.cpp)
        set(OXBOW_RCLONE_CRYPT_PLATFORM_LIBS OpenSSL::Crypto)
    endif()
    target_sources(oxbowcore PRIVATE ${OXBOW_RCLONE_CRYPT_SOURCES}
                                     ${OXBOW_RCLONE_CRYPT_PLATFORM_SOURCES})
    target_link_libraries(oxbowcore PRIVATE Sodium::Sodium ${OXBOW_RCLONE_CRYPT_PLATFORM_LIBS})
    target_compile_definitions(oxbowcore PRIVATE OXBOW_WITH_RCLONE_CRYPT)
endif()

# 纯逻辑两模块核心与测试库都编，作业与向导 UI 只进核心
if(OXBOW_PLATFORM STREQUAL "win" AND OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER)
    target_sources(oxbowcore PRIVATE
        src/installer/DependencyCatalog.cpp
        src/installer/DependencyCatalog.h
        src/installer/DependencyInstallJob.cpp
        src/installer/DependencyInstallJob.h
        src/installer/DependencySwap.cpp
        src/installer/DependencySwap.h
        src/installer/InstallerStrings.h
        src/ui/DependencyInstallerWizard.cpp
        src/ui/DependencyInstallerWizard.h
    )
    target_compile_definitions(oxbowcore PRIVATE OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER)
    target_link_libraries(oxbowcore PRIVATE version)
endif()

# Windows 专属集成：dwmapi 供 DWM 圆角、ole32 / uuid 供 CLSID_TaskbarList、advapi32 读系统深浅色
# 与 RegCreateKeyEx 一族、shell32 供 SHChangeNotify（文件关联写键，N212）
if(OXBOW_PLATFORM STREQUAL "win")
    target_sources(oxbowcore PRIVATE
        src/platform/ScreensaverInhibitorWin.cpp
        src/platform/TaskbarIntegration.cpp
        src/platform/TaskbarIntegration.h
        src/platform/TaskbarState.h
        src/platform/WinAssoc.cpp
        src/platform/WinFrameBackend.cpp
        src/platform/WinFrameBackend.h
    )
    target_link_libraries(oxbowcore PRIVATE dwmapi ole32 uuid advapi32 shell32)
endif()

# X11 专用助手（EWMH 直发置顶）仅 Linux 参与构建；源内不叠平台守卫——构建条件即唯一权威，
# 错平台编进来会在缺 X11 头 / 库处直接失败
if(OXBOW_PLATFORM STREQUAL "linux")
    target_sources(oxbowcore PRIVATE
        src/platform/ScreensaverInhibitorLinux.cpp
        src/platform/WaylandFrameBackend.cpp
        src/platform/WaylandFrameBackend.h
        src/platform/X11FrameBackend.cpp
        src/platform/X11FrameBackend.h
        src/platform/X11Util.cpp
        src/platform/X11Util.h
    )
    target_link_libraries(oxbowcore PRIVATE X11::X11 X11::xcb Qt6::DBus)
endif()

if(OXBOW_PLATFORM STREQUAL "mac")
    target_sources(oxbowcore PRIVATE
        src/platform/CocoaFrameBackend.mm
        src/platform/CocoaFrameBackend.h
        src/platform/MacAppEvents.cpp
        src/platform/MacAppEvents.h
        src/platform/ScreensaverInhibitorMac.cpp
    )
    target_link_libraries(oxbowcore PRIVATE "${OXBOW_APPKIT_FRAMEWORK}"
                                            "${OXBOW_FOUNDATION_FRAMEWORK}"
                                            "${OXBOW_IOKIT_FRAMEWORK}")
    # macOS 的 MODULE 默认 -undefined error，核心仍按未定义符号引用 mpv_*，故保留此例外
    target_link_options(oxbowcore PRIVATE "-Wl,-undefined,dynamic_lookup,-headerpad_max_install_names")
    # macOS SDK 把 OpenGL 整族标为 deprecated；一次性压掉，不散写 #pragma
    target_compile_definitions(oxbowcore PRIVATE GL_SILENCE_DEPRECATION)
    # ARC 落在语言级编译选项上：PCH 按目标选项生成，按文件给会让
    # cmake_pch.objcxx.hxx.pch 与带 -fobjc-arc 的 .mm 的 ARC 状态不一致而拒绝复用
    target_compile_options(oxbowcore PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
endif()

if(OXBOW_WINTRACE)
    target_sources(oxbowcore PRIVATE
        src/windowtrace/TraceNative.h
        src/windowtrace/TraceTable.h
        src/windowtrace/WindowTrace.cpp
        src/windowtrace/WindowTrace.h
        src/windowtrace/WindowTraceDriver.cpp
        src/windowtrace/WindowTraceDriver.h
    )
    if(OXBOW_PLATFORM STREQUAL "win")
        target_sources(oxbowcore PRIVATE src/windowtrace/TraceNative_win.cpp)
    elseif(OXBOW_PLATFORM STREQUAL "linux")
        target_sources(oxbowcore PRIVATE src/windowtrace/TraceNative_linux.cpp)
    elseif(OXBOW_PLATFORM STREQUAL "mac")
        target_sources(oxbowcore PRIVATE src/windowtrace/TraceNative_mac.mm)
    endif()
    target_compile_definitions(oxbowcore PRIVATE OXBOW_WINTRACE)
endif()

# 产物名三平台统一为 oxbowcore；PREFIX "" 去掉 lib 前缀。插件形态的部署名 main.<ext>
# 由部署段改名，不设平台专属 OUTPUT_NAME
set_target_properties(oxbowcore PROPERTIES PREFIX "" OUTPUT_NAME "oxbowcore")

# 图标字体内嵌为资源，静态构建下随二进制走，无外部文件部署
qt_add_resources(oxbowcore "fonts"
    PREFIX "/fonts"
    BASE "fonts"
    FILES fonts/MaterialSymbolsRounded_Filled-Regular.ttf
)

# macOS 图标带底板
if(OXBOW_PLATFORM STREQUAL "mac")
    set(OXBOW_APP_ICON_SVG icon/macos/oxbow.svg)
else()
    set(OXBOW_APP_ICON_SVG icon/oxbow.svg)
endif()
set_source_files_properties(${OXBOW_APP_ICON_SVG} PROPERTIES QT_RESOURCE_ALIAS oxbow.svg)
qt_add_resources(oxbowcore "icon"
    PREFIX "/icon"
    FILES ${OXBOW_APP_ICON_SVG}
)

qt_add_translations(oxbowcore MERGE_QT_TRANSLATIONS
    LUPDATE_OPTIONS -no-obsolete
    TS_FILES translations/oxbow_zh_CN.ts
)

# ---------------------------------------------------------------------------
# 部署（仅 Windows：windeployqt 与 DLL 语义；其他平台只出编译产物）
# ---------------------------------------------------------------------------

# MediaInfo.dll 动态加载、不链接；存在才拷，缺失只跳过
set(MEDIAINFO_DLL "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/mediainfo/MediaInfo.dll")

# 宿主形态：exe 留在构建产物目录，同目录的 oxbowcore.dll 在此铺开 Qt 运行库
if(OXBOW_PLATFORM STREQUAL "win")
    if(NOT OXBOW_STATIC)
        add_custom_command(TARGET oxbowcore POST_BUILD
            COMMAND ${WINDEPLOYQT_EXE} --no-translations --compiler-runtime "$<TARGET_FILE:oxbowcore>")
    endif()
    if(OXBOW_RCLONE_CRYPT_DEPLOY_DLL)
        add_custom_command(TARGET oxbowcore POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:Sodium::Sodium>" "$<TARGET_FILE_DIR:oxbowcore>")
    endif()
    if(EXISTS "${MEDIAINFO_DLL}")
        add_custom_command(TARGET oxbowcore POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MEDIAINFO_DLL}" "$<TARGET_FILE_DIR:oxbowcore>")
    endif()
endif()

# 插件目录形态：mpv 只按插件目录下的 main.dll 加载，静态形态取核心本体、动态形态取加载壳
if(OXBOW_PLATFORM STREQUAL "win" AND MPV_BIN_DIR)
    set(OXBOW_SCRIPT_DIR "${MPV_BIN_DIR}/portable_config/scripts/oxbow")
    if(OXBOW_STATIC)
        add_custom_command(TARGET oxbowcore POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${OXBOW_SCRIPT_DIR}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:oxbowcore> "${OXBOW_SCRIPT_DIR}/main.dll")
    else()
        add_custom_command(TARGET oxbowcore POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${OXBOW_SCRIPT_DIR}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:oxbow_loader> "${OXBOW_SCRIPT_DIR}/main.dll"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:oxbowcore> "${OXBOW_SCRIPT_DIR}/oxbowcore.dll"
            COMMAND ${WINDEPLOYQT_EXE} --no-translations --compiler-runtime "${OXBOW_SCRIPT_DIR}/oxbowcore.dll")
    endif()
    if(OXBOW_RCLONE_CRYPT_DEPLOY_DLL)
        add_custom_command(TARGET oxbowcore POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:Sodium::Sodium>" "${OXBOW_SCRIPT_DIR}")
    endif()
    if(EXISTS "${MEDIAINFO_DLL}")
        add_custom_command(TARGET oxbowcore POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MEDIAINFO_DLL}" "${OXBOW_SCRIPT_DIR}/MediaInfo.dll")
    endif()
endif()

# 核心与宿主同位 Contents/MacOS；拷贝挂成 ALL，增量只编核心时也能更新 bundle
if(OXBOW_PLATFORM STREQUAL "mac")
    add_custom_target(oxbow_bundle_core ALL
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:oxbowcore>
                $<TARGET_FILE_DIR:oxbow>
        DEPENDS oxbowcore
        COMMENT "Copying oxbowcore into oxbow.app")
    add_dependencies(oxbow_bundle_core oxbow)
endif()

# ---------------------------------------------------------------------------
# 单元测试：默认不构建，一类一可执行（QTest）+ 测试静态库，被测源码只编一份
# ---------------------------------------------------------------------------
if(OXBOW_BUILD_TESTS)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    enable_testing()

    add_library(oxbow_testlib STATIC
        src/AppPaths.cpp
        src/AppPaths.h
        src/BookmarkManager.cpp
        src/BookmarkManager.h
        src/CustomToolManager.cpp
        src/CustomToolManager.h
        src/ExternalTool.cpp
        src/ExternalTool.h
        src/HttpClient.cpp
        src/HttpClient.h
        src/Logging.cpp
        src/Logging.h
        src/MediaInfoHelper.cpp
        src/MediaInfoHelper.h
        src/ServiceRegistry.h
        src/SubtitleExtractor.cpp
        src/SubtitleExtractor.h
        src/TraversalPolicy.h
        src/UpdateChecker.cpp
        src/UpdateChecker.h
        src/Util.cpp
        src/Util.h
        src/Version.cpp
        src/Version.h
        src/WindowStateHost.h

        src/core_shim_common.h

        src/mpvbridge/InputConf.cpp
        src/mpvbridge/InputConf.h
        src/mpvbridge/MpvApiPort.h
        src/mpvbridge/MpvConf.cpp
        src/mpvbridge/MpvConf.h
        src/mpvbridge/MpvKeyName.cpp
        src/mpvbridge/MpvKeyName.h

        src/streams/ByteStream.h
        src/streams/FileByteStream.cpp
        src/streams/FileByteStream.h
        src/streams/HttpByteStream.cpp
        src/streams/HttpByteStream.h
        src/streams/StreamEndpoint.h
        src/streams/StreamRangeServer.cpp
        src/streams/StreamRangeServer.h
        src/streams/StreamTransit.cpp
        src/streams/StreamTransit.h

        src/entities/EmbyEntity.h
        src/entities/HttpEntity.h
        src/entities/JellyfinEntity.h
        src/entities/LocalFileEntity.h
        src/entities/PlaylistEntity.cpp
        src/entities/PlaylistEntity.h
        src/entities/StdinEntity.h
        src/entities/UnknownEntity.h

        src/providers/DirProvider.cpp
        src/providers/DirProvider.h
        src/providers/EmbyProvider.cpp
        src/providers/EmbyProvider.h
        src/providers/ExternalProvider.cpp
        src/providers/ExternalProvider.h
        src/providers/JellyfinProvider.cpp
        src/providers/JellyfinProvider.h
        src/providers/PlaylistProvider.cpp
        src/providers/PlaylistProvider.h
        src/providers/ProviderCatalog.cpp
        src/providers/ProviderCatalog.h
        src/providers/ProviderSettingsPage.cpp
        src/providers/ProviderSettingsPage.h
        src/providers/ScriptListProvider.cpp
        src/providers/ScriptListProvider.h
        src/providers/StaticProvider.cpp
        src/providers/StaticProvider.h
        src/providers/WebDavProvider.cpp
        src/providers/WebDavProvider.h

        src/playlist/Playlist.cpp
        src/playlist/Playlist.h
        src/playlist/PlaylistFile.cpp
        src/playlist/PlaylistFile.h
        src/playlist/PlaylistRegistry.cpp
        src/playlist/PlaylistRegistry.h
        src/playlist/ScriptListChannel.cpp
        src/playlist/ScriptListChannel.h
        src/playlist/ScriptListSpec.cpp
        src/playlist/ScriptListSpec.h

        src/playbackreport/PlaybackReporter.h
        src/playbackreport/PlaybackReporterRegistry.cpp
        src/playbackreport/PlaybackReporterRegistry.h
        src/playbackreport/PlaybackSnapshot.cpp
        src/playbackreport/PlaybackSnapshot.h
        src/playbackreport/ReporterSwitchCatalog.cpp
        src/playbackreport/ReporterSwitchCatalog.h

        src/ui/AppearanceManager.cpp
        src/ui/AppearanceManager.h
        src/ui/ControlBarButton.cpp
        src/ui/ControlBarButton.h
        src/ui/ExtensionFilterEdit.cpp
        src/ui/ExtensionFilterEdit.h
        src/ui/FilterListWidget.cpp
        src/ui/FilterListWidget.h
        src/ui/MaterialIconCatalog.cpp
        src/ui/MaterialIconCatalog.h
        src/ui/MiniAspectTracker.h
        src/ui/ScriptActionSpec.cpp
        src/ui/ScriptActionSpec.h
        src/ui/ScriptMenuSpec.cpp
        src/ui/ScriptMenuSpec.h
        src/ui/ThemedIconEngine.cpp
        src/ui/ThemedIconEngine.h
        src/ui/WindowPlacementState.h
        src/ui/WindowTitleBar.cpp
        src/ui/WindowTitleBar.h

        src/ai/AiSubtitleCatalog.cpp
        src/ai/AiSubtitleCatalog.h
        src/ai/SrtAssembler.cpp
        src/ai/SrtAssembler.h

        src/shim/ShimOptions.cpp
        src/shim/ShimOptions.h
    )
    target_include_directories(oxbow_testlib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
                                                    ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(oxbow_testlib PUBLIC Qt6::Widgets Qt6::Concurrent Qt6::Network Qt6::OpenGLWidgets)
    target_precompile_headers(oxbow_testlib PRIVATE src/pch.h)
    # Version.cpp 以 OXBOW_BUILDING_TESTS 形态编：不吃每轮必变的 revision.h，否则测试库与
    # 全部测试 exe 逐轮重链
    target_compile_definitions(oxbow_testlib PRIVATE OXBOW_BUILDING_TESTS)

    # 链接必须 PUBLIC：SODIUM_STATIC 与本特性的宏要传到本库编译单元与各测试 exe
    # （PRIVATE 只传链接、不传宏）
    if(OXBOW_WITH_RCLONE_CRYPT)
        target_sources(oxbow_testlib PRIVATE ${OXBOW_RCLONE_CRYPT_SOURCES}
                                             ${OXBOW_RCLONE_CRYPT_PLATFORM_SOURCES})
        target_link_libraries(oxbow_testlib PUBLIC Sodium::Sodium ${OXBOW_RCLONE_CRYPT_PLATFORM_LIBS})
        target_compile_definitions(oxbow_testlib PUBLIC OXBOW_WITH_RCLONE_CRYPT)
    endif()

    if(OXBOW_PLATFORM STREQUAL "win" AND OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER)
        target_sources(oxbow_testlib PRIVATE
            src/installer/DependencyCatalog.cpp
            src/installer/DependencyCatalog.h
            src/installer/DependencySwap.cpp
            src/installer/DependencySwap.h
            src/installer/InstallerStrings.h
        )
        target_compile_definitions(oxbow_testlib PUBLIC OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER)
    endif()

    # 宏 PUBLIC：测试 exe 以 REUSE_FROM 复用本库 PCH，宏状态必须一致，PRIVATE 时宏不传播、
    # gch 因 _UNICODE 未定义被弃用
    target_compile_definitions(oxbow_testlib PUBLIC UNICODE _UNICODE)

    if(OXBOW_PLATFORM STREQUAL "mac")
        # macOS SDK 把 OpenGL 整族标为 deprecated；PCH 已含 Qt OpenGL 头，测试侧一并压掉
        target_compile_definitions(oxbow_testlib PRIVATE GL_SILENCE_DEPRECATION)
    endif()

    if(OXBOW_PLATFORM STREQUAL "win")
        target_link_libraries(oxbow_testlib PRIVATE ole32 shell32)
    endif()

    # 静态库资源不被引用不入链接，测试侧由 Q_INIT_RESOURCE 兜底
    qt_add_resources(oxbow_testlib "fonts"
        PREFIX "/fonts"
        BASE "fonts"
        FILES fonts/MaterialSymbolsRounded_Filled-Regular.ttf
    )

    function(oxbow_add_test name)
        add_executable(oxbow_tests_${name} tests/tst_${name}.cpp)
        target_include_directories(oxbow_tests_${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_precompile_headers(oxbow_tests_${name} REUSE_FROM oxbow_testlib)
        target_link_libraries(oxbow_tests_${name} PRIVATE oxbow_testlib Qt6::Test)
        add_test(NAME ${name} COMMAND oxbow_tests_${name})
        # 各 exe 的 Qt 导入集不同，部署面按并集算：注册完毕后统一挂一次 windeployqt
        set(_oxbow_test_targets ${_oxbow_test_targets} oxbow_tests_${name} PARENT_SCOPE)
        if(OXBOW_RCLONE_CRYPT_DEPLOY_DLL)
            add_custom_command(TARGET oxbow_tests_${name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:Sodium::Sodium>" "$<TARGET_FILE_DIR:oxbow_tests_${name}>")
        endif()
    endfunction()

    oxbow_add_test(MpvConf)
    oxbow_add_test(InputConf)
    oxbow_add_test(PlaylistEntity)
    oxbow_add_test(PlaylistFile)
    oxbow_add_test(PlaylistMovePlan)
    oxbow_add_test(HttpClient)
    oxbow_add_test(DirProvider)
    oxbow_add_test(WebDavProvider)
    oxbow_add_test(ExternalProvider)
    oxbow_add_test(Util)
    oxbow_add_test(AppPaths)
    oxbow_add_test(UpdateChecker)
    oxbow_add_test(Logging)
    oxbow_add_test(BookmarkManager)
    oxbow_add_test(CustomToolManager)
    oxbow_add_test(StreamTransit)
    oxbow_add_test(SubtitleExtractor)
    oxbow_add_test(PlaylistRegistry)
    oxbow_add_test(HttpByteStream)
    oxbow_add_test(FileByteStream)
    oxbow_add_test(StreamRangeServer)
    oxbow_add_test(ExtensionFilterEdit)
    oxbow_add_test(FilterList)
    oxbow_add_test(PlaybackReporterRegistry)
    oxbow_add_test(ReporterSwitchCatalog)
    oxbow_add_test(PlaybackSnapshot)
    oxbow_add_test(TaskbarIntegration)
    oxbow_add_test(ScreensaverInhibitor)
    oxbow_add_test(ScriptActionSpec)
    oxbow_add_test(ScriptMenuSpec)
    oxbow_add_test(ScriptListSpec)
    oxbow_add_test(ScriptListChannel)
    oxbow_add_test(ScriptListProvider)
    oxbow_add_test(WindowTitleBar)
    oxbow_add_test(FrameMetrics)
    oxbow_add_test(ExternalTool)
    oxbow_add_test(IconSource)
    oxbow_add_test(MaterialIconCatalog)
    oxbow_add_test(AiSubtitleCatalog)
    oxbow_add_test(SrtAssembler)
    oxbow_add_test(WindowPlacementState)
    oxbow_add_test(MiniAspectTracker)
    oxbow_add_test(AppearanceIconTint)
    oxbow_add_test(ShimOptions)
    # crypt 两套件与特性同进退；FileByteStream 是通用传输，不受门禁影响
    if(OXBOW_WITH_RCLONE_CRYPT)
        oxbow_add_test(RcloneCrypt)
        oxbow_add_test(RcloneCryptProvider)
    endif()
    if(OXBOW_PLATFORM STREQUAL "win" AND OXBOW_WITH_OPTIONAL_DEPENDENCY_INSTALLER)
        oxbow_add_test(DependencyCatalog)
        oxbow_add_test(DependencySwap)
    endif()

    # 一次 windeployqt 吃全部测试 exe：逐个挂会漏依赖（首个注册者恰是依赖最小者）；挂最后
    # 一个 exe 的 POST_BUILD 并对其余加依赖。多个 windeployqt 并发拷同一目录会撞车
    if(OXBOW_PLATFORM STREQUAL "win" AND NOT OXBOW_STATIC AND _oxbow_test_targets)
        list(POP_BACK _oxbow_test_targets _oxbow_test_last)
        set(_oxbow_test_files "$<TARGET_FILE:${_oxbow_test_last}>")
        foreach(_exe IN LISTS _oxbow_test_targets)
            list(APPEND _oxbow_test_files "$<TARGET_FILE:${_exe}>")
        endforeach()
        add_custom_command(TARGET ${_oxbow_test_last} POST_BUILD
            COMMAND ${WINDEPLOYQT_EXE} --no-translations --compiler-runtime
                    --include-plugins qoffscreen ${_oxbow_test_files})
        if(_oxbow_test_targets)
            add_dependencies(${_oxbow_test_last} ${_oxbow_test_targets})
        endif()
        # 核心那次 windeployqt 也写这个目录，靠这条依赖把它排在这之前
        add_dependencies(${_oxbow_test_last} oxbowcore)
    endif()
endif()
