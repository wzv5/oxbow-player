#!/usr/bin/env python3
"""Windows 侧 wintrace 驱动：起真 mpv、跑剧本、按需注入真指针/键盘。

与 Linux 的 wintrace_drive.py 分工：那边借合成器与 ydotool 施压，这里没有合成器
通道，外部面只有 Win32——内部剧本交插件自带驱动自己跑（本脚本只等 done），手势
剧本由这里用 SendInput 真注入（指针坐标、按键都走系统输入队列，命中测试与消息派
发都是产品真实路径，不是进程内触发）。

用法：
  python tests/wintrace_win.py --scenario cover-seq --trace build/wt-cover.csv --judge
  python tests/wintrace_win.py --scenario mini-drag --trace build/wt-drag.csv --judge
  python tests/wintrace_win.py --scenario press-toggle --trace build/wt-key.csv --judge
"""

import argparse
import ctypes
import os
import subprocess
import sys
import time
from ctypes import wintypes

# 轨迹读取与命令行写入与 Linux 驱动、判据脚本共用（直跑时 sys.path[0] 即本目录）
import wintrace_common as wc

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

ULONG_PTR = ctypes.c_ulonglong if ctypes.sizeof(ctypes.c_void_p) == 8 else ctypes.c_ulong

MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
KEYEVENTF_KEYUP = 0x0002
INPUT_MOUSE = 0
INPUT_KEYBOARD = 1

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", ULONG_PTR)]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wintypes.WORD), ("wScan", wintypes.WORD), ("dwFlags", wintypes.DWORD),
                ("time", wintypes.DWORD), ("dwExtraInfo", ULONG_PTR)]


class INPUT(ctypes.Structure):
    class _Value(ctypes.Union):
        _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT)]

    _anonymous_ = ("value",)
    _fields_ = [("type", wintypes.DWORD), ("value", _Value)]


user32.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(INPUT), ctypes.c_int]
user32.SendInput.restype = wintypes.UINT
user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user32.ClientToScreen.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.GetForegroundWindow.restype = wintypes.HWND


def set_dpi_aware():
    """物理坐标必须先声明 DPI 感知：否则 SetCursorPos 收到的是缩放后的虚拟坐标，
    命中测试落在别的逻辑像素上（缩放屏上直接错位整窗）。"""
    try:
        user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # PER_MONITOR_AWARE_V2
    except (AttributeError, OSError):
        try:
            user32.SetProcessDPIAware()
        except (AttributeError, OSError):
            pass


def send_input(kind, vk=0, flags=0):
    """一次只送一条事件：两个 INPUT 的数组实测 SendInput 回 0（ERROR_INVALID_PARAMETER），
    单条 byref 正常——按键也不需要原子成对，按下与抬起分两次发即可。"""
    if kind == INPUT_MOUSE:
        item = INPUT(type=INPUT_MOUSE, value=INPUT._Value(mi=MOUSEINPUT(0, 0, 0, flags, 0, 0)))
    else:
        item = INPUT(type=INPUT_KEYBOARD, value=INPUT._Value(ki=KEYBDINPUT(vk, 0, flags, 0, 0)))
    if user32.SendInput(1, ctypes.byref(item), ctypes.sizeof(INPUT)) != 1:
        raise OSError(ctypes.get_last_error(), "SendInput failed")


def move_cursor(x, y):
    user32.SetCursorPos(int(x), int(y))


def mouse(button_flags):
    send_input(INPUT_MOUSE, flags=button_flags)


def press_key(vk):
    send_input(INPUT_KEYBOARD, vk=vk)
    time.sleep(0.03)
    send_input(INPUT_KEYBOARD, vk=vk, flags=KEYEVENTF_KEYUP)


VK_I = 0x49


def focus(hwnd):
    user32.ShowWindow(hwnd, 5)
    if user32.GetForegroundWindow() == hwnd:
        return True
    cur = kernel32.GetCurrentThreadId()
    fg = user32.GetWindowThreadProcessId(user32.GetForegroundWindow(), None)
    user32.AttachThreadInput(fg, cur, True)
    ok = bool(user32.SetForegroundWindow(hwnd))
    user32.AttachThreadInput(fg, cur, False)
    return ok


def default_mpv():
    """本仓适配的 mpv 放在主仓 `_temp/mpv`（`public/` 是子仓，向上再取一层）。"""
    candidates = [os.path.join(ROOT, "_temp", "mpv", "mpv.exe"),
                  os.path.join(os.path.dirname(ROOT), "_temp", "mpv", "mpv.exe")]
    for path in candidates:
        if os.path.exists(path):
            return os.path.abspath(path)
    return candidates[0]


def ready_detail(trace):
    rows = wc.rows_of(wc.read_rows(trace), "ready")
    return rows[0] if rows else None


def window_handle(trace, pid):
    row = ready_detail(trace)
    wid = wc.detail_field(row, "wid") if row else ""
    if wid.isdigit() and int(wid):
        return int(wid)
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def callback(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            rect = wintypes.RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(rect))
            area = (rect.right - rect.left) * (rect.bottom - rect.top)
            if area > 0:
                found.append((area, hwnd))
        return True

    user32.EnumWindows(callback, 0)
    return max(found)[1] if found else 0


class ScreenMap:
    """逻辑坐标（轨迹里的 geo）→ 屏幕物理坐标。客户区原点取 ClientToScreen，
    比例取物理客户区 / 逻辑尺寸（等于窗口 DPR），不另读系统 DPI。"""

    def __init__(self, hwnd, geo):
        rect = wintypes.RECT()
        user32.GetClientRect(hwnd, ctypes.byref(rect))
        origin = wintypes.POINT(0, 0)
        user32.ClientToScreen(hwnd, ctypes.byref(origin))
        self.origin = (origin.x, origin.y)
        self.client = (rect.right - rect.left, rect.bottom - rect.top)
        self.geo = geo

    def point(self, lx, ly):
        sx = self.origin[0] + lx * self.client[0] / max(1, self.geo[0])
        sy = self.origin[1] + ly * self.client[1] / max(1, self.geo[1])
        return int(round(sx)), int(round(sy))


def latest_geo(trace, cover=None):
    """取最后一行的客户区矩形；给定 cover 时只要该形态的行（拖拽期间形态不变）。"""
    for row in reversed(wc.read_rows(trace)):
        if row[0] not in ("event", "settle", "ready", "request"):
            continue
        if cover and wc.cover_of(row) != cover:
            continue
        geo = wc.parse_geo(row[wc.COL_GEO])
        if geo:
            return geo
    return None


def screen_size(trace):
    row = ready_detail(trace)
    geo = wc.parse_geo(row[wc.COL_SCREEN_GEO]) if row else None
    return (geo[0], geo[1]) if geo else (0, 0)


def resize_rows(trace):
    return sum(1 for row in wc.read_rows(trace)
               if row[0] == "event" and row[wc.COL_ACTION] == "resize")


def drag_edge(trace, hwnd, geo, step_px, steps, tag, edge, cover):
    """按住一条边沿拖：命中点往窗内缩 3 逻辑像素（热区带宽 6），否则落在客户区
    内容上（视频子窗让出命中测试只覆盖热区带）。

    命中本身可能不稳：按下先走一段，看有没有新 resize 行，没出就松开重来（两次）。
    窗口贴住屏幕右边时右沿抓不到（再往右无处可去），改从左边拖。
    """
    w, h = geo[:2]
    for attempt in range(2):
        lx = 3 if edge == "left" else w - 3
        ly = h // 2
        point = ScreenMap(hwnd, (w, h)).point(lx, ly)
        move_cursor(*point)
        time.sleep(0.25)
        mark = resize_rows(trace)
        mouse(MOUSEEVENTF_LEFTDOWN)
        move_cursor(point[0] + step_px, point[1])
        time.sleep(0.25)
        if resize_rows(trace) == mark:
            mouse(MOUSEEVENTF_LEFTUP)
            wc.note(trace, f"gesture={tag};grab-miss;attempt={attempt + 1}")
            fresh = latest_geo(trace, cover)
            if not fresh:
                break
            w, h = fresh[:2]
            continue
        wc.note(trace, f"gesture={tag};edge={edge};target={point[0]},{point[1]};align=True;"
                       f"from={w}x{h};step={step_px};attempt={attempt + 1}")
        try:
            for step in range(steps):
                # 真拖拽不会匀速到底：三分之一处停一拍，量“松手前停顿”会不会换轴
                if step == steps // 3:
                    wc.note(trace, f"drag-hold={tag};after={step}")
                    time.sleep(0.35)
                move_cursor(point[0] + step_px * (step + 2), point[1])
                time.sleep(0.02)
                if step % 8 == 0:
                    wc.note(trace, f"drag-step={step + 1}")
        finally:
            mouse(MOUSEEVENTF_LEFTUP)
        time.sleep(0.8)
        after = latest_geo(trace, "mini")
        if after:
            wc.note(trace, f"gesture-result={tag};from={w}x{h};to={after[0]}x{after[1]}")
            return after
        return None
    wc.note(trace, f"gesture={tag};grab-failed")
    return None


def run_drag(trace, hwnd):
    """小窗保比必须真拖：先向外拉大，再向内压到下限。"""
    geo = latest_geo(trace, "mini")
    if not geo:
        print("drag: no mini geometry", file=sys.stderr)
        return False
    screen_w, _ = screen_size(trace)
    # 贴住屏幕右沿时右沿的抓取区在屏外（指针够不到），改从左边拖、step 符号反过来
    if screen_w and geo[2] + geo[0] >= screen_w - 2:
        edge, grow_step = "left", -6
    else:
        edge, grow_step = "right", 6
    grown = drag_edge(trace, hwnd, geo, grow_step, 30, "grow", edge, "mini")
    if not grown:
        return False
    shrunk = drag_edge(trace, hwnd, grown, -grow_step * 2, 40, "shrink", edge, "mini")
    if not shrunk:
        return False
    if shrunk[0] > grown[0]:
        print("drag: shrink did not shrink", file=sys.stderr)
        return False
    return True


def run_title(trace, hwnd, mode):
    geo = latest_geo(trace)
    if not geo:
        return False
    w, h, _, _ = geo
    point = ScreenMap(hwnd, (w, h)).point(w // 2, 14)
    move_cursor(*point)
    time.sleep(0.25)
    wc.note(trace, f"gesture={mode};target={point[0]},{point[1]};align=True")
    if mode == "title-dblclick":
        mouse(MOUSEEVENTF_LEFTDOWN)
        mouse(MOUSEEVENTF_LEFTUP)
        time.sleep(0.08)
        mouse(MOUSEEVENTF_LEFTDOWN)
        mouse(MOUSEEVENTF_LEFTUP)
    else:
        mouse(MOUSEEVENTF_LEFTDOWN)
        try:
            for index in range(10):
                move_cursor(point[0] - 12 * (index + 1), point[1] - 8 * (index + 1))
                time.sleep(0.02)
        finally:
            mouse(MOUSEEVENTF_LEFTUP)
    time.sleep(0.9)
    return True


def ensure_foreground(trace, hwnd):
    """键盘只投给前台窗：小窗退出会重摆窗口并换激活，每轮都得重新抢回前台。
    抢不到就点一下客户区（单点 = 暂停，idle 下无副作用），注入点击本身即前台许可。"""
    if focus(hwnd):
        return True
    geo = latest_geo(trace)
    if not geo:
        return False
    w, h, _, _ = geo
    point = ScreenMap(hwnd, (w, h)).point(w // 2, h // 2)
    move_cursor(*point)
    time.sleep(0.15)
    mouse(MOUSEEVENTF_LEFTDOWN)
    mouse(MOUSEEVENTF_LEFTUP)
    time.sleep(0.35)
    return focus(hwnd)


def wait_cover(trace, start, want, timeout=4.0):
    """等 start 之后的新行里出现 want 形态；超时返回最后一次观察到的形态。"""
    deadline = time.time() + timeout
    observed = ""
    while time.time() < deadline:
        rows = wc.read_rows(trace)
        if len(rows) > start:
            observed = wc.last_cover(rows)
            if observed == want:
                return want
        time.sleep(0.2)
    return observed


def run_press(trace, hwnd, rounds):
    """键盘反复进出小窗：用户路径（键位表认领的 I），不是进程内 trigger。"""
    if not ensure_foreground(trace, hwnd):
        print("press: cannot take foreground", file=sys.stderr)
        return False
    for index in range(rounds):
        time.sleep(0.3)
        want = "normal" if index % 2 else "mini"
        from_cover = wc.last_cover(wc.read_rows(trace))
        ensure_foreground(trace, hwnd)
        wc.note(trace, f"press=round{index + 1};from={from_cover};want={want}")
        start = len(wc.read_rows(trace))
        press_key(VK_I)
        cover = wait_cover(trace, start, want)
        geo = latest_geo(trace) or (0, 0, 0, 0)
        wc.note(trace, f"press-result=round{index + 1};cover={cover};geo={geo[0]}x{geo[1]}")
        if cover != want:
            return False
        # 等落定再发下一次：本剧本量的是"每按一次都真翻形态"，连按会把多次请求挤进同一次
        # 形态切换的编排里，测的就不是单次路径了
        time.sleep(0.5)
    return True


GESTURES = ("title-drag", "title-dblclick", "mini-drag", "press-toggle")


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("--scenario", required=True)
    parser.add_argument("--trace", required=True)
    parser.add_argument("--mpv", default=default_mpv())
    parser.add_argument("--config-dir", default="")
    parser.add_argument("--log", default="")
    parser.add_argument("--rounds", type=int, default=0)
    parser.add_argument("--judge", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args(argv[1:])

    set_dpi_aware()

    trace = os.path.abspath(args.trace)
    log = args.log or (trace + ".stderr.log")
    for path in (trace, trace + ".cmd", log):
        if os.path.exists(path):
            os.remove(path)

    env = dict(os.environ)
    env["OXBOW_WINTRACE_TRACE"] = trace
    env["OXBOW_WINTRACE"] = args.scenario
    env["OXBOW_LOG_MODE"] = "1"

    command = [args.mpv]
    if args.config_dir:
        command.append(f"--config-dir={args.config_dir}")
    command += ["--idle", "--force-window", "--vo=gpu"]

    stderr = open(log, "w", encoding="utf-8")
    process = subprocess.Popen(command, env=env, stdout=subprocess.DEVNULL, stderr=stderr)
    ok = True
    gesture = args.scenario in GESTURES
    try:
        if not wc.waited(trace, lambda row: row[0] == "ready", 30):
            print("win: no ready row", file=sys.stderr)
            return 3
        if args.scenario in ("press-mini", "press-cover"):
            # 合成器施压类剧本：Windows 没有能“替客户端改矩形”的通道，这里不做
            # 降级替代（按键路径另有 press-toggle），宁可显式未覆盖
            print("win: compositor-pressure scenario is not covered on Windows", file=sys.stderr)
            return 3
        if gesture:
            # 手势剧本先等驱动的等待标记：mini-drag 由内部剧本自己建小窗（await-external），
            # 其余剧本没有内部步（driver=external）
            marker = "await-external" if args.scenario == "mini-drag" else "driver=external"
            if not wc.waited(trace,
                             lambda row: row[0] == "note" and marker in row[wc.COL_DETAIL], 20):
                print(f"win: no {marker} note", file=sys.stderr)
                return 3
            hwnd = window_handle(trace, process.pid)
            if not hwnd:
                ok = False
            elif args.scenario == "mini-drag":
                ok = run_drag(trace, hwnd)
            elif args.scenario in ("title-drag", "title-dblclick"):
                ok = run_title(trace, hwnd, args.scenario)
            else:  # press-toggle
                ok = run_press(trace, hwnd, args.rounds or 6)
            wc.write_cmd(trace, f"done={'external' if ok else 'channel-failed'}")
        if not wc.waited(trace, lambda row: row[0] == "done", args.timeout):
            print("win: no done row (timeout)", file=sys.stderr)
            return 3
    finally:
        mouse(MOUSEEVENTF_LEFTUP)  # 任何路径都松开左键
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
        stderr.close()

    if args.judge:
        return subprocess.run([sys.executable, os.path.join(HERE, "wintrace.py"),
                               trace]).returncode
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
