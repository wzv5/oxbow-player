#!/bin/sh
# 由 icon/macos/*.svg 出 .icns 与 Assets.car（N207）。只用 macOS 自带的 sips / iconutil /
# actool：手工执行、产物入库，构建与 CI 只拷贝，不跑本脚本。
#
# 用法：scripts/macos_icons.sh
#   输入 icon/macos/{oxbow,document}.svg（矢量源由 scripts/gen_icons.ps1 出）
#   输出 icon/macos/{oxbow,document}.icns 与 icon/macos/Assets.car（asset 名 oxbow）

set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
src="$root/icon/macos"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT INT TERM

# ---- icns：10 档 ----
for name in oxbow document; do
    iconset="$work/$name.iconset"
    mkdir -p "$iconset"
    for px in 16 32 64 128 256 512 1024; do
        sips -s format png --resampleHeightWidth "$px" "$px" "$src/$name.svg" \
            --out "$work/$name-$px.png" >/dev/null
    done
    cp "$work/$name-16.png" "$iconset/icon_16x16.png"
    cp "$work/$name-32.png" "$iconset/icon_16x16@2x.png"
    cp "$work/$name-32.png" "$iconset/icon_32x32.png"
    cp "$work/$name-64.png" "$iconset/icon_32x32@2x.png"
    cp "$work/$name-128.png" "$iconset/icon_128x128.png"
    cp "$work/$name-256.png" "$iconset/icon_128x128@2x.png"
    cp "$work/$name-256.png" "$iconset/icon_256x256.png"
    cp "$work/$name-512.png" "$iconset/icon_256x256@2x.png"
    cp "$work/$name-512.png" "$iconset/icon_512x512.png"
    cp "$work/$name-1024.png" "$iconset/icon_512x512@2x.png"
    iconutil -c icns "$iconset" -o "$src/$name.icns"
    echo ">> wrote icon/macos/$name.icns"
done

# ---- Assets.car：只有应用图标进 car；asset 名固定 oxbow，须与 CFBundleIconName 一致 ----
catalog="$work/oxbow.xcassets/oxbow.appiconset"
mkdir -p "$catalog"
for px in 16 32 128 256 512; do
    sips -s format png --resampleHeightWidth "$px" "$px" "$src/oxbow.svg" \
        --out "$catalog/icon-$px.png" >/dev/null
    sips -s format png --resampleHeightWidth "$((px * 2))" "$((px * 2))" "$src/oxbow.svg" \
        --out "$catalog/icon-$px@2x.png" >/dev/null
done
cat > "$catalog/Contents.json" <<'JSON'
{
  "images" : [
    { "filename" : "icon-16.png",    "idiom" : "mac", "scale" : "1x", "size" : "16x16" },
    { "filename" : "icon-16@2x.png", "idiom" : "mac", "scale" : "2x", "size" : "16x16" },
    { "filename" : "icon-32.png",    "idiom" : "mac", "scale" : "1x", "size" : "32x32" },
    { "filename" : "icon-32@2x.png", "idiom" : "mac", "scale" : "2x", "size" : "32x32" },
    { "filename" : "icon-128.png",    "idiom" : "mac", "scale" : "1x", "size" : "128x128" },
    { "filename" : "icon-128@2x.png", "idiom" : "mac", "scale" : "2x", "size" : "128x128" },
    { "filename" : "icon-256.png",    "idiom" : "mac", "scale" : "1x", "size" : "256x256" },
    { "filename" : "icon-256@2x.png", "idiom" : "mac", "scale" : "2x", "size" : "256x256" },
    { "filename" : "icon-512.png",    "idiom" : "mac", "scale" : "1x", "size" : "512x512" },
    { "filename" : "icon-512@2x.png", "idiom" : "mac", "scale" : "2x", "size" : "512x512" }
  ],
  "info" : { "author" : "xcode", "version" : 1 }
}
JSON
xcrun actool --compile "$work" --platform macosx --minimum-deployment-target 26.0 \
    --app-icon oxbow --output-partial-info-plist "$work/partial.plist" \
    "$work/oxbow.xcassets" >/dev/null
cp "$work/Assets.car" "$src/Assets.car"
echo ">> wrote icon/macos/Assets.car"
