#!/usr/bin/env bash
# Oxbow Linux AppImage packaging: assemble the AppDir, run linuxdeploy (Qt pass + package), emit one file.
#
#   linux_appimage.sh [--build-dir build] [--work-dir <dir>] [--tools-dir <dir>]
#
# --build-dir  build tree holding oxbow and oxbowcore.so; default build
# --work-dir   where AppDir, the generated AppRun and the AppImage land; default the repo root
# --tools-dir  directory with linuxdeploy and linuxdeploy-plugin-qt AppImages, both executable; default PATH
#
# Relative paths resolve against the repo root.

set -euo pipefail

die() { echo "linux_appimage: $*" >&2; exit 1; }

build_dir=build
work_dir=
tools_dir=

while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help) sed -n '2,/^$/p' "$0"; exit 0 ;;
        --build-dir|--work-dir|--tools-dir) ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    [ $# -ge 2 ] && [ -n "$2" ] || die "missing value for $1"
    case "$1" in
        --build-dir) build_dir=$2 ;;
        --work-dir) work_dir=$2 ;;
        --tools-dir) tools_dir=$2 ;;
    esac
    shift 2
done

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
absolute() { case "$1" in /*) printf '%s\n' "$1" ;; *) printf '%s\n' "$repo_root/$1" ;; esac; }

build_dir=$(absolute "$build_dir")
work_dir=$(absolute "${work_dir:-.}")

appdir="$work_dir/AppDir"
apprun="$work_dir/AppRun"
output=oxbow-linux-x64.AppImage

for artifact in oxbow oxbowcore.so; do
    [ -f "$build_dir/$artifact" ] || die "build artifact missing: $build_dir/$artifact (configure and build first)"
done

# 每次从空 AppDir 重建：复用上一轮的目录会把残留静默带进包
rm -rf "$appdir"
mkdir -p "$appdir/usr/bin" \
         "$appdir/usr/lib" \
         "$appdir/usr/plugins/wayland-graphics-integration-client" \
         "$appdir/usr/share/applications" \
         "$appdir/usr/share/icons/hicolor/scalable/apps"

install -m 0755 "$build_dir/oxbow" "$appdir/usr/bin/oxbow"
install -m 0755 "$build_dir/oxbowcore.so" "$appdir/usr/lib/oxbowcore.so"
install -m 0644 "$repo_root/scripts/oxbow-player.desktop" \
    "$appdir/usr/share/applications/oxbow-player.desktop"
install -m 0644 "$repo_root/icon/oxbow.svg" \
    "$appdir/usr/share/icons/hicolor/scalable/apps/oxbow.svg"
# .DirIcon 只能从顶层的 <Icon>.png / .xpm 造：只给 SVG 时 appimagetool 报 .DirIcon 不存在
install -m 0644 "$repo_root/icon/oxbow.png" "$appdir/oxbow.png"

# AppRun 是包装的入口：只为把 applicationDirPath 落到 usr/bin，好让 Qt 读到 usr/bin/qt.conf
cat > "$apprun" <<'APPRUN'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
exec "$HERE/usr/bin/oxbow" "$@"
APPRUN
chmod 0755 "$apprun"

# Qt 的 wayland 图形集成一族由 --plugin qt 漏收，落位后工具会按 AppDir 逐 ELF 补依赖
qt_plugins=$(qmake6 -query QT_INSTALL_PLUGINS)
[ -d "$qt_plugins/wayland-graphics-integration-client" ] || die "wayland graphics integration plugins not found under $qt_plugins"
cp -a "$qt_plugins/wayland-graphics-integration-client/." \
    "$appdir/usr/plugins/wayland-graphics-integration-client/"

# 两个库都不在任何 ELF 的 DT_NEEDED 里（运行期 dlopen），只能显式 --library
library() { ldconfig -p | awk -v name="$1" '$1 == name { print $NF; exit }'; }
libmpv=$(library libmpv.so.2)
libmediainfo=$(library libmediainfo.so.0)
[ -n "$libmpv" ] || die "libmpv.so.2 not found via ldconfig -p"
[ -n "$libmediainfo" ] || die "libmediainfo.so.0 not found via ldconfig -p"

# linuxdeploy 按名字在 PATH 上找插件；工具目录须前置，两件文件名的 .AppImage 后缀顺手抹掉
if [ -n "$tools_dir" ]; then
    tools_dir=$(absolute "$tools_dir")
    shim="$work_dir/.appimage-tools"
    rm -rf "$shim"
    mkdir -p "$shim"
    for tool in "$tools_dir"/*.AppImage; do
        [ -x "$tool" ] || die "tool missing or not executable: $tool"
        ln -sf "$tool" "$shim/$(basename "$tool" .AppImage)"
    done
    PATH="$shim:$PATH"
fi
command -v linuxdeploy >/dev/null || die "linuxdeploy not found (pass --tools-dir or put it on PATH)"

export APPIMAGE_EXTRACT_AND_RUN=1
export NO_STRIP=1
export EXTRA_PLATFORM_PLUGINS=libqwayland.so
export LDAI_COMP=zstd
export LDAI_OUTPUT=$output
export LDAI_NO_APPSTREAM=1

cd "$work_dir"
linuxdeploy --appdir "$appdir" \
    --library "$libmpv" \
    --library "$libmediainfo" \
    --exclude-library 'libvulkan*' \
    --plugin qt \
    --executable "$appdir/usr/bin/oxbow" \
    --desktop-file "$appdir/usr/share/applications/oxbow-player.desktop" \
    --icon-file "$appdir/usr/share/icons/hicolor/scalable/apps/oxbow.svg" \
    --custom-apprun "$apprun" \
    --output appimage

[ -f "$work_dir/$output" ] || die "expected output missing: $work_dir/$output"
printf '%s\n' "$work_dir/$output"
