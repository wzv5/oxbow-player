#!/usr/bin/env python3
"""真 X 会话的悬停回归探针：交权给 WM 做缩放 / 移动之后，指针进按钮行还收不收到 Enter。

跑法（测试机，:0 上的纯 X11 会话）：

    python3 tests/x11_hover_probe.py --trace /tmp/wt-hover.csv --config-dir /tmp/wt-mpv-config
    python3 tests/x11_hover_probe.py --scenario move --trace /tmp/wt-hover2.csv

自己起 mpv（`OXBOW_WINTRACE=record`），用 XTEST 注入真指针：先把指针甩到屏幕原点对齐，
再绝对移到窗口右沿内缩 4px（或标题栏中点），按下、逐拍外拖、松开；然后移进底部按钮行，
看轨迹里有没有 `pointer` 的 `enter` 链。

判据只有一条：**拖完之后进按钮行必须出 pointer 行**。一条都没有就说明客户端没再收到
指针。退出码：0 通过 / 1 失败 / 3 未覆盖（没 ready、几何读不到）。
"""

import argparse
import ctypes
import os
import subprocess
import sys
import time

x11 = ctypes.CDLL("libX11.so.6")
xtst = ctypes.CDLL("libXtst.so.6")
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XFlush.argtypes = [ctypes.c_void_p]
xtst.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                      ctypes.c_ulong]
xtst.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int,
                                      ctypes.c_ulong]


def parse_geo(text):
    """WxH+X+Y -> (w, h, x, y)。"""
    if not text:
        return None
    head, _, pos = text.partition("+")
    try:
        width, height = head.split("x")
        x, y = pos.split("+")
        return int(width), int(height), int(x), int(y)
    except ValueError:
        return None


def read_rows(path):
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8", newline="") as handle:
        return [line.rstrip("\n").split(",") for line in handle if line.strip()]


def wait_for(path, predicate, timeout=25.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate(read_rows(path)):
            return True
        time.sleep(0.2)
    return False


def last_ts(path):
    rows = read_rows(path)
    return int(rows[-1][1]) if rows else 0


def pointer_after(path, since_ms):
    return [row for row in read_rows(path)
            if row[0] == "pointer" and row[1].isdigit() and int(row[1]) > since_ms]


class Input:
    def __init__(self):
        self.display = x11.XOpenDisplay(os.environ.get("DISPLAY", ":0").encode())
        if not self.display:
            raise SystemExit("cannot open display")

    def move(self, x, y, delay=0.04):
        xtst.XTestFakeMotionEvent(self.display, -1, int(x), int(y), 0)
        x11.XFlush(self.display)
        time.sleep(delay)

    def button(self, down, delay=0.2):
        xtst.XTestFakeButtonEvent(self.display, 1, 1 if down else 0, 0)
        x11.XFlush(self.display)
        time.sleep(delay)


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("--trace", default="/tmp/wt-hover.csv")
    parser.add_argument("--mpv", default="mpv")
    parser.add_argument("--config-dir", default="/tmp/wt-mpv-config")
    parser.add_argument("--scenario", choices=("resize", "move"), default="resize")
    parser.add_argument("--attach", action="store_true",
                        help="复用已在跑的实例（只读轨迹，不重启 mpv）")
    args = parser.parse_args(argv[1:])

    trace = os.path.abspath(args.trace)
    process = None
    if not args.attach:
        for path in (trace, trace + ".cmd"):
            if os.path.exists(path):
                os.remove(path)
        env = dict(os.environ)
        env["OXBOW_WINTRACE_TRACE"] = trace
        env["OXBOW_WINTRACE"] = "record"
        process = subprocess.Popen([args.mpv, f"--config-dir={args.config_dir}", "--idle",
                                    "--force-window", "--vo=gpu"], env=env,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        if not wait_for(trace, lambda rows: any(r[0] == "ready" for r in rows)):
            print("probe: no ready row", file=sys.stderr)
            return 3
        ready = next(r for r in read_rows(trace) if r[0] == "ready")
        geo = parse_geo(ready[14])
        if not geo:
            print("probe: no geometry in ready row", file=sys.stderr)
            return 3
        width, height, gx, gy = geo
        sender = Input()

        # 指针先甩到 (0,0) 对齐（X 会把指针夹在屏幕内），之后绝对坐标才有确定起点
        sender.move(0, 0)
        if args.scenario == "move":
            title = (gx + width // 2, gy + 14)
            sender.move(*title)
            time.sleep(0.4)
            sender.button(True)
            for step in range(10):
                sender.move(title[0] + 12 * (step + 1), title[1] + 8 * (step + 1), 0.05)
            sender.button(False)
        else:
            edge = (gx + width - 4, gy + height // 2)
            sender.move(*edge)
            time.sleep(0.4)
            sender.button(True)
            for step in range(12):
                sender.move(edge[0] + 6 * (step + 1), edge[1], 0.05)
            sender.button(False)
        time.sleep(1.0)

        current = None
        for row in reversed(read_rows(trace)):
            if row[0] == "event" and row[7] in ("move", "resize"):
                current = parse_geo(row[14])
                break
        current = current or geo
        mark = last_ts(trace)

        sender.move(current[2] + 40, current[3] + current[1] - 40)
        time.sleep(1.2)
        rows = pointer_after(trace, mark)
        if not rows:
            print("probe: RED 拖完之后进按钮行没有任何 pointer 行（悬停失效）")
            return 1
        print(f"probe: GREEN 拖完之后指针进入 {[row[7] for row in rows][:8]}")
        return 0
    finally:
        if process:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
