#!/bin/sh
# N193：造两段短样片。无流时 videoRatio() 回退 16:9，保比判据就失去区分度，
# 故至少要一段非 16:9 的素材。样片本体不入仓储，用时现造。
set -eu
out=${1:-$(dirname "$0")}
mkdir -p "$out"

# 4:3
ffmpeg -y -f lavfi -i testsrc2=size=640x480:rate=30:duration=4 \
    -c:v libx264 -pix_fmt yuv420p -movflags +faststart "$out/wt-4x3.mp4" >/dev/null 2>&1
# 2.39:1（宽银幕）
ffmpeg -y -f lavfi -i testsrc2=size=1280x536:rate=30:duration=4 \
    -c:v libx264 -pix_fmt yuv420p -movflags +faststart "$out/wt-239.mp4" >/dev/null 2>&1

ls -l "$out"/wt-4x3.mp4 "$out"/wt-239.mp4
