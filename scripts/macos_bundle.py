#!/usr/bin/env python3
"""macOS 自包含包部署（N207）：把图标、libmpv、MediaInfo 入包，macdeployqt 之后收敛依赖
闭包、改写成 @rpath、写 qt.conf、删绝对 rpath、ad-hoc 签名，.app 目录改名成对外显示名。

用法：macos_bundle.py --app <构建出的 oxbow.app> --prefix <依赖前缀>

--prefix 先于 PATH 定来源：两个包管理器同时装的机器上，PATH 里的 macdeployqt 未必属于
--prefix，指错了会把另一来源的 Qt 拷进包，故只认 --prefix 下的那一份。
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

# 系统库与 Apple 私有框架不进包；其余绝对路径一律收进 Frameworks
SYSTEM_PREFIXES = ("/System/", "/usr/lib/", "/Library/Apple/")
# macdeployqt 给宿主注入的改写目标；同一前缀的引用统一改回 @rpath
EXECUTABLE_FRAMEWORKS = "@executable_path/../Frameworks/"
# @rpath 的展开靠这条 rpath。核心与插件都是宿主 dlopen 起来的，dyld 沿加载链回落到主
# 可执行文件的 rpath，故只补宿主一条；macdeployqt 中途失手时这里是兜底
FRAMEWORKS_RPATH = "@executable_path/../Frameworks"
FRAMEWORK_TAIL = re.compile(r"/([^/]+\.framework/.*)$")
RPATH_ITER = re.compile(r"^\s*path (.+) \(offset \d+\)$", re.M)
# 入库的图标二进制与仓根：图标与 libmpv / MediaInfo 同属入包，缺一份即出包失败
ICON_FILES = ("oxbow.icns", "document.icns", "Assets.car")
REPO_ROOT = Path(__file__).resolve().parent.parent
# 对外显示名（.app 目录名）；可执行文件仍是 Contents/MacOS/oxbow，plist 的 CFBundleExecutable 不变
BUNDLE_NAME = "Oxbow Player.app"

QT_CORE = re.compile(
    r"^(.*?/(?:QtCore\.framework/Versions/[^/]+/QtCore|libQt6Core\.[0-9.]+\.dylib))$"
)


def note(message):
    print(">> %s" % message, flush=True)


def die(message):
    print("macos_bundle: %s" % message, file=sys.stderr, flush=True)
    raise SystemExit(1)


def run(args, allow_fail=False):
    """跑外部命令；stderr 一律原样透出，失败即停（allow_fail 时返回码交给调用方）"""
    proc = subprocess.run([str(a) for a in args], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True)
    if proc.stderr:
        sys.stderr.write(proc.stderr)
    if proc.returncode != 0 and not allow_fail:
        die("%s failed (%d): %s" % (Path(args[0]).name, proc.returncode,
                                    " ".join(str(a) for a in args)))
    return proc


def capture(args):
    return run(args).stdout


def is_macho(path):
    # 跳过符号链接：framework 根的 Foo 指向 Versions/A/Foo，实体自己会被枚举到
    return path.is_file() and not path.is_symlink() and "Mach-O" in capture(["file", "-b", path])


def find_machos(root):
    return [p for p in sorted(root.rglob("*")) if is_macho(p)]


def deps_of(path):
    """otool -L 的依赖项（首行是文件自己的 install name，一并返回）"""
    lines = capture(["otool", "-L", path]).splitlines()[1:]
    return [line.strip().split(" (compatibility version")[0].strip()
            for line in lines if line.strip()]


def own_id(path):
    lines = capture(["otool", "-D", path]).splitlines()
    return lines[1].strip() if len(lines) > 1 else ""


def rpaths_of(path):
    return [m.group(1).strip()
            for m in RPATH_ITER.finditer(capture(["otool", "-l", path]))]


def ref_tail(path):
    """改写目标的尾段：framework 保留 Versions 层级，其余取裸名"""
    match = FRAMEWORK_TAIL.search(path)
    return match.group(1) if match else os.path.basename(path)


def is_system(path):
    return path.startswith(SYSTEM_PREFIXES)


def deploy(source, tail, frameworks):
    """把缺失依赖拷进 Frameworks，返回新落地的 Mach-O（framework 整包拷、保符号链接）"""
    target = frameworks / tail
    if ".framework/" in source:
        root = source.split(".framework/")[0] + ".framework"
        copied = frameworks / os.path.basename(root)
        shutil.copytree(root, copied, symlinks=True, dirs_exist_ok=True)
        fresh = [p for p in copied.rglob("*") if is_macho(p)]
    else:
        shutil.copy(source, target)  # copy 跟随符号链接，落成实体文件
        os.chmod(target, 0o755)
        fresh = [target]
    if target.exists() and own_id(target):
        run(["install_name_tool", "-id", "@rpath/" + tail, target])
    return fresh


def find_macdeployqt(prefix):
    """只认 --prefix 这一套 Qt：PATH 上那份未必同源，串版本会把别处的 Qt 插件拷进包"""
    for candidate in (prefix / "libexec/qt6/bin/macdeployqt", prefix / "bin/macdeployqt"):
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate
    return None


def find_libmpv(prefix):
    """取带版本号的实体文件：宿主按裸名 dlopen，只认与 ABI 对应的版本名"""
    versioned = sorted((prefix / "lib").glob("libmpv.[0-9]*.dylib"))
    plain = sorted((prefix / "lib").glob("libmpv*.dylib"))
    for candidate in versioned + plain:
        if candidate.exists():
            return candidate.resolve()
    return None


def qt_lib_dir(core):
    """从核心的 QtCore 引用反推 Qt 的 lib 目录，不靠 macdeployqt 的位置猜"""
    for dep in deps_of(core):
        match = QT_CORE.match(dep)
        if not match:
            continue
        path = match.group(1)
        if ".framework/" in path:
            return Path(path.split(".framework/")[0] + ".framework").parent
        return Path(path).parent
    return None


def resolve_closure(machos, frameworks):
    """工作队列：每个 Mach-O 只读一次依赖，新拷进来的入队；一个文件的改动合成一次
    install_name_tool 调用。"""
    queue = list(machos)
    seen = set()
    while queue:
        file = queue.pop()
        if file in seen:
            continue
        seen.add(file)
        own = own_id(file)
        changes = []
        for dep in deps_of(file):
            if dep.startswith(("@rpath/", "@loader_path/")):
                continue
            if dep.startswith(EXECUTABLE_FRAMEWORKS):
                changes.append((dep, "@rpath/" + ref_tail(dep)))
                continue
            if dep.startswith("@executable_path/") or dep == own or is_system(dep):
                continue
            if not os.path.exists(dep):
                die("unresolved dependency: %s (in %s)" % (dep, file))
            tail = ref_tail(dep)
            if not (frameworks / tail).exists():
                fresh = deploy(dep, tail, frameworks)
                machos.extend(fresh)
                queue.extend(fresh)
                note("deployed %s" % tail)
            changes.append((dep, "@rpath/" + tail))
        if not changes:
            continue
        args = ["install_name_tool"]
        for old, new in changes:
            args += ["-change", old, new]
        run(args + [file])
    return machos


def write_qt_conf(resources):
    (resources / "qt.conf").write_text(
        "[Paths]\nPlugins = PlugIns\nFrameworks = Frameworks\n", encoding="utf-8")
    note("wrote Resources/qt.conf")


def stage_icons(resources):
    """图标是入库的二进制资产，构建只编译窗口图标那份 SVG；拷进包由这里做，缺项即停"""
    for name in ICON_FILES:
        source = REPO_ROOT / "icon" / "macos" / name
        if not source.is_file():
            die("icon asset missing: %s" % source)
        shutil.copy(source, resources / name)
    note("staged %d icon assets" % len(ICON_FILES))


def name_bundle(app):
    """目录名取对外显示名：构建产物叫 oxbow.app，包内可执行文件、plist 键值与布局都不动
    （CFBundleExecutable 是内部身份，改名只碰目录这一层）"""
    if app.name == BUNDLE_NAME:
        return app
    target = app.with_name(BUNDLE_NAME)
    if target.exists():
        die("bundle already present: %s; remove it or package from a fresh build" % target)
    app.rename(target)
    note("renamed %s -> %s" % (app.name, BUNDLE_NAME))
    return target


def strip_absolute_rpaths(machos):
    """绝对 LC_RPATH 会在装了同名前缀库的用户机上抢先命中，@rpath 就不再指向包内"""
    for file in machos:
        absolute = [r for r in rpaths_of(file) if not r.startswith("@")]
        if not absolute:
            continue
        args = ["install_name_tool"]
        for rpath in absolute:
            args += ["-delete_rpath", rpath]
        run(args + [file])


def ensure_frameworks_rpath(main):
    """@rpath 全靠这条展开；macdeployqt 中途失手时补上，否则包能签出来却加载不了"""
    if FRAMEWORKS_RPATH in rpaths_of(main):
        return
    run(["install_name_tool", "-add_rpath", FRAMEWORKS_RPATH, main])
    note("added %s to %s" % (FRAMEWORKS_RPATH, main.name))


def sign(machos, app):
    note("signing %d Mach-O" % len(machos))
    for file in machos:
        run(["codesign", "--force", "-s", "-", file])
    run(["codesign", "--force", "-s", "-", app])


def main():
    parser = argparse.ArgumentParser(description="Deploy Oxbow.app for standalone distribution")
    parser.add_argument("--app", required=True, help="bundle built by cmake (…/oxbow.app)")
    parser.add_argument("--prefix", required=True, help="dependency prefix (/opt/homebrew or /opt/local)")
    options = parser.parse_args()

    app = Path(options.app).resolve()
    prefix = Path(options.prefix)
    macos = app / "Contents/MacOS"
    frameworks = app / "Contents/Frameworks"
    resources = app / "Contents/Resources"

    # ---- 前置条件：缺项即停，不猜替代来源 ----
    if not macos.is_dir():
        die("not a bundle: %s" % app)
    if not (prefix / "lib").is_dir():
        die("prefix has no lib: %s" % prefix)

    # 输入必须是构建产物：在已部署的成品上重跑，macdeployqt 会把整包框架重做一遍、
    # 再全量重签，代价远高于重建
    deployed = [str(p) for p in (frameworks, app / "Contents/PlugIns", app / "Contents/_CodeSignature")
                if p.exists()]
    if deployed:
        die("already deployed: %s; rebuild first: rm -rf '%s' && cmake . && cmake --build ."
            % (", ".join(deployed), app))

    macdeployqt = find_macdeployqt(prefix)
    if not macdeployqt:
        die("macdeployqt not found under %s (wrong --prefix, or Qt missing)" % prefix)

    core = macos / "oxbowcore.so"
    qtlib = qt_lib_dir(core) if core.is_file() else None
    if not qtlib or not qtlib.is_dir():
        die("Qt lib dir not found from %s; --prefix must provide Qt" % core)

    libmpv = find_libmpv(prefix)
    # 缺 libmpv 按打包错误处理
    if not libmpv:
        die("libmpv not found under %s/lib (packaging error: escalate, do not substitute)" % prefix)

    libmediainfo = prefix / "lib/libmediainfo.0.dylib"
    if not libmediainfo.is_file():
        die("libmediainfo.0.dylib not found under %s/lib" % prefix)

    expected_arch = capture(["uname", "-m"]).strip()
    built_arch = capture(["lipo", "-archs", macos / "oxbow"]).strip()
    if built_arch != expected_arch:
        die("bundle arch does not match host arch (%s != %s)" % (built_arch, expected_arch))

    # ---- 改名：目录名是对外身份，Contents/MacOS/oxbow 仍是内部身份（CFBundleExecutable 不变） ----
    app = name_bundle(app)
    macos = app / "Contents/MacOS"
    frameworks = app / "Contents/Frameworks"
    resources = app / "Contents/Resources"

    note("macdeployqt: %s" % macdeployqt)
    note("Qt lib dir:  %s" % qtlib)

    # ---- 入包：图标进 Resources；MediaInfo 与核心同位（AppPaths 的模块目录即此处），
    #      libmpv 进 Frameworks ----
    frameworks.mkdir(parents=True, exist_ok=True)
    resources.mkdir(parents=True, exist_ok=True)
    stage_icons(resources)
    shutil.copy(libmpv, frameworks / libmpv.name)
    shutil.copy(libmediainfo, macos / libmediainfo.name)
    note("staged %s and %s" % (libmpv.name, libmediainfo.name))

    # ---- Qt 半程 ----
    # 它对头部空位不足的库只打 ERROR 而退出码仍为 0，引用改写由闭包补、签名最后统一重做，
    # 故非零退出只记录不中断
    note("running macdeployqt")
    if run([macdeployqt, app, "-libpath=%s" % qtlib, "-always-overwrite"],
           allow_fail=True).returncode != 0:
        note("macdeployqt exited non-zero; continuing (rewrite and re-sign below)")

    # ---- 闭包：macdeployqt 收手后包内容只由本脚本增加，清单算一次就够了 ----
    machos = resolve_closure(find_machos(app / "Contents"), frameworks)
    note("resolved %d Mach-O" % len(machos))

    write_qt_conf(resources)
    strip_absolute_rpaths(machos)
    ensure_frameworks_rpath(macos / "oxbow")
    sign(machos, app)

    note("done: %s" % app)


if __name__ == "__main__":
    main()
