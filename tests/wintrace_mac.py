#!/usr/bin/env python3
"""macOS 侧 wintrace 驱动：起 oxbow.app、跑剧本、按需注入真指针。

与 Linux / Windows 两套的分工一致：内部剧本交插件自带驱动自己跑（本脚本只等 done），
手势剧本由这里用 CGEventPost 真注入——事件走窗口服务器与命中测试，落到的是产品真实
路径，不是进程内 trigger。

mac 的独有前提：
- 合成指针要辅助功能授权（TCC 认会话宿主，不认脚本文件；换机 / 换会话要重新授权）。
- 系统标题栏归 AppKit，双击 zoom 不经产品，产品形态也不会因此翻——`title-dblclick`
  先真跑一次，取不到覆盖态就按未覆盖报（退出码 3）。
- 没有合成器施压口，`press-mini` / `press-cover` 一律未覆盖；键盘施压 `press-toggle` /
  `press-mini-key` 走 CGEventPost 真按键（与指针同一张授权），前提是能把被测进程顶到前台。

用法：
  python tests/wintrace_mac.py --scenario cover-seq --trace /tmp/wt-cover.csv --judge
  python tests/wintrace_mac.py --scenario title-drag --trace /tmp/wt-drag.csv --judge
"""

import argparse
import ctypes
import os
import subprocess
import sys
import time

import wintrace_common as wc

HERE = os.path.dirname(os.path.abspath(__file__))

# 轨迹列序里的 frame_geo 没有共用常量（wintrace_common 只给判据用得到的那几列）
COL_FRAME_GEO = 15

DEFAULT_APP = os.path.expanduser("~/oxbow-build-wintrace/oxbow.app/Contents/MacOS/oxbow")

# 被测层分派：手势剧本要注入，其余剧本只等 done 或按未覆盖收尾
GESTURES = ("title-drag", "title-dblclick", "mini-drag", "press-toggle", "press-mini-key")
UNCOVERED = {
    "press-mini": "no-synthesizer-port",
    "press-cover": "no-synthesizer-port",
}

# 段间隔：实测 20 段 × 30ms 只落地 6 条 move，段距太密会被窗口服务器合帧
STEP_MS = 0.07

AS = ctypes.CDLL("/System/Library/Frameworks/ApplicationServices.framework/ApplicationServices")
AS.AXIsProcessTrusted.restype = ctypes.c_bool
CG = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")


class CGPoint(ctypes.Structure):
    _fields_ = [("x", ctypes.c_double), ("y", ctypes.c_double)]


CG.CGEventCreateMouseEvent.restype = ctypes.c_void_p
CG.CGEventCreateMouseEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint32, CGPoint, ctypes.c_uint32]
CG.CGEventPost.argtypes = [ctypes.c_uint32, ctypes.c_void_p]
CG.CGEventPost.restype = None
CG.CGEventSetIntegerValueField.argtypes = [ctypes.c_void_p, ctypes.c_int32, ctypes.c_int64]
CG.CGWarpMouseCursorPosition.argtypes = [CGPoint]
CG.CGWarpMouseCursorPosition.restype = ctypes.c_int32

LEFTDOWN, LEFTUP, DRAGGED = 1, 2, 6
K_CG_MOUSE_EVENT_CLICK_STATE = 1
K_CG_MOUSE_EVENT_SUBTYPE = 12


def accessible():
    return bool(AS.AXIsProcessTrusted())


def move_to(x, y):
    """先把真指针挪过去：命中测试看的是窗口服务器里的光标位置，光把坐标写进事件
    不动光标时，标题栏那条 AppKit 拖动环路拿不到位移（实测按下去毫无反应）。"""
    CG.CGWarpMouseCursorPosition(CGPoint(x, y))


def post(kind, x, y, clicks=0, drag=False):
    event = CG.CGEventCreateMouseEvent(None, kind, CGPoint(x, y), 0)
    if clicks:
        CG.CGEventSetIntegerValueField(event, K_CG_MOUSE_EVENT_CLICK_STATE, clicks)
    if drag:
        CG.CGEventSetIntegerValueField(event, K_CG_MOUSE_EVENT_SUBTYPE, 1)
    CG.CGEventPost(0, event)


def click(x, y, clicks=1):
    move_to(x, y)
    time.sleep(0.12)
    post(LEFTDOWN, x, y, clicks=clicks)
    time.sleep(0.02)
    post(LEFTUP, x, y, clicks=clicks)


# 键盘注入：合成键只投给前台 app，而 mac 没有 SetForegroundWindow，故先用 AX 的
# AXFrontmost 顶前台（授权与指针同一张），顶不动再退回 NSRunningApplication。
# 键码是物理键：kVK_ANSI_I 落的是布局翻译前的那个键，IME 截走时按键到不了产品。
KVK_ANSI_I = 34
KVK_ANSI_F = 3

CF = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
CF.CFStringCreateWithCString.restype = ctypes.c_void_p
CF.CFStringCreateWithCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32]
CF.CFBooleanGetValue.restype = ctypes.c_bool
CF.CFBooleanGetValue.argtypes = [ctypes.c_void_p]
CF.CFRelease.argtypes = [ctypes.c_void_p]
CF.CFBooleanTrue = ctypes.c_void_p.in_dll(CF, "kCFBooleanTrue")

AS.AXUIElementCreateApplication.restype = ctypes.c_void_p
AS.AXUIElementCreateApplication.argtypes = [ctypes.c_int32]
AS.AXUIElementCopyAttributeValue.restype = ctypes.c_int32
AS.AXUIElementCopyAttributeValue.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                             ctypes.POINTER(ctypes.c_void_p)]
AS.AXUIElementSetAttributeValue.restype = ctypes.c_int32
AS.AXUIElementSetAttributeValue.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]

CG.CGEventCreateKeyboardEvent.restype = ctypes.c_void_p
CG.CGEventCreateKeyboardEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint16, ctypes.c_bool]


def cf_str(text):
    return CF.CFStringCreateWithCString(None, text.encode("utf-8"), 0x08000100)  # UTF-8


def objc_lib():
    """libobjc 句柄；AppKit 要先载入，objc_getClass 才找得到它的类。"""
    objc = ctypes.CDLL("/usr/lib/libobjc.A.dylib")
    objc.objc_getClass.restype = ctypes.c_void_p
    objc.objc_getClass.argtypes = [ctypes.c_char_p]
    objc.sel_registerName.restype = ctypes.c_void_p
    objc.sel_registerName.argtypes = [ctypes.c_char_p]
    objc.objc_msgSend.restype = ctypes.c_void_p
    objc.objc_msgSend.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    ctypes.CDLL("/System/Library/Frameworks/AppKit.framework/AppKit")
    return objc


def frontmost(pid):
    """读 AXFrontmost；读不到返回 None（授权不足或进程已退）。"""
    app = AS.AXUIElementCreateApplication(pid)
    if not app:
        return None
    name = cf_str("AXFrontmost")
    value = ctypes.c_void_p()
    status = AS.AXUIElementCopyAttributeValue(app, name, ctypes.byref(value))
    CF.CFRelease(name)
    CF.CFRelease(app)
    if status != 0 or not value:
        return None
    result = bool(CF.CFBooleanGetValue(value))
    CF.CFRelease(value)
    return result


def front_pid():
    """窗口服务器认定的前台 app pid（NSWorkspace）；读不到返回 None。

    AXFrontmost 会误报：合成键实际投给了别的 app，"键会落到谁"只能问这一侧。
    """
    objc = objc_lib()
    workspace = objc.objc_msgSend(objc.objc_getClass(b"NSWorkspace"),
                                  objc.sel_registerName(b"sharedWorkspace"))
    if not workspace:
        return None
    app = objc.objc_msgSend(workspace, objc.sel_registerName(b"frontmostApplication"))
    if not app:
        return None
    objc.objc_msgSend.restype = ctypes.c_int
    return int(objc.objc_msgSend(app, objc.sel_registerName(b"processIdentifier")))


def ax_activate(pid):
    app = AS.AXUIElementCreateApplication(pid)
    if not app:
        return False
    name = cf_str("AXFrontmost")
    status = AS.AXUIElementSetAttributeValue(app, name, CF.CFBooleanTrue)
    CF.CFRelease(name)
    CF.CFRelease(app)
    return status == 0


def objc_activate(pid):
    """AX 顶不动时的退路：NSRunningApplication activateWithOptions:3。"""
    objc = objc_lib()
    instance = objc.objc_msgSend(
        objc.objc_getClass(b"NSRunningApplication"),
        objc.sel_registerName(b"runningApplicationWithProcessIdentifier:"), pid)
    if not instance:
        return False
    objc.objc_msgSend.restype = ctypes.c_bool
    objc.objc_msgSend.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint64]
    return bool(objc.objc_msgSend(instance, objc.sel_registerName(b"activateWithOptions:"), 3))


def is_front(pid):
    """前台判据：AXFrontmost 只作快路径，落定与否以 NSWorkspace 的进程号为准。"""
    real = front_pid()
    if real is None:
        return bool(frontmost(pid))
    return real == pid


def activate(trace, pid):
    """把被测进程顶到前台；返回用了哪条路（用于轨迹里留证）。"""
    if is_front(pid):
        return "already"
    for name, attempt in (("ax", ax_activate), ("objc", objc_activate)):
        if attempt(pid):
            time.sleep(0.4)
            if is_front(pid):
                return name
    return "failed"


def press_key(code):
    """按一次物理键：只发按下与抬起，不夹修饰键（产品键位表认的是裸键）。"""
    for down in (True, False):
        event = CG.CGEventCreateKeyboardEvent(None, code, down)
        CG.CGEventPost(0, event)
        CF.CFRelease(event)
        time.sleep(0.02)


def press_i():
    press_key(KVK_ANSI_I)


def press_f():
    press_key(KVK_ANSI_F)


def ready_row(trace):
    rows = wc.rows_of(wc.read_rows(trace), "ready")
    return rows[0] if rows else None


def screen_size(trace):
    row = ready_row(trace)
    geo = wc.parse_geo(row[wc.COL_SCREEN_GEO]) if row else None
    return (geo[0], geo[1]) if geo else (0, 0)


def latest_frame(trace, cover=None):
    """最后一行的 frame 矩形（w, h, x, y）。CG 的全局坐标与 Qt 的 frameGeometry
    实测逐像素一致，dpr=1 下可直接当落点用。"""
    for row in reversed(wc.read_rows(trace)):
        if row[0] not in ("event", "settle", "ready", "request"):
            continue
        if cover and wc.cover_of(row) != cover:
            continue
        geo = wc.parse_geo(row[COL_FRAME_GEO])
        if geo:
            return geo
    return None


def resize_count(trace):
    return sum(1 for row in wc.read_rows(trace)
               if row[0] == "event" and row[wc.COL_ACTION] == "resize")


def drag(from_point, dx, dy, steps, tag, trace):
    """按下 → 分段落点 → 抬起。段距按实测放慢，太密会被合帧（resize 行不够数）；
    每一步都同步挪真指针，AppKit 的拖动环路按光标算位移。"""
    x0, y0 = from_point
    move_to(x0, y0)
    time.sleep(0.15)
    post(LEFTDOWN, x0, y0)
    time.sleep(0.35)
    try:
        for index in range(1, steps + 1):
            x, y = x0 + dx * index / steps, y0 + dy * index / steps
            move_to(x, y)
            post(DRAGGED, x, y, drag=True)
            time.sleep(STEP_MS)
            if index % 8 == 0:
                wc.note(trace, f"drag-step={tag};{index}")
    finally:
        move_to(x0 + dx, y0 + dy)
        post(LEFTUP, x0 + dx, y0 + dy)


def run_title(trace, mode):
    frame = latest_frame(trace)
    if not frame:
        print("mac: no frame geometry", file=sys.stderr)
        return False
    width, _, left, top = frame
    # 标题栏实测 28pt，落点取 frame 顶边下 14pt。合成事件能命中它（双击真能触发
    # 原生 zoom），但拉不起 AppKit 的窗口移动环路，故 title-drag 走到这里只为取证
    point = (left + width // 2, top + 14)
    wc.note(trace, f"gesture={mode};target={int(point[0])},{int(point[1])};align=True")
    if mode == "title-dblclick":
        click(point[0], point[1], clicks=1)
        time.sleep(0.06)
        click(point[0], point[1], clicks=2)
        time.sleep(1.5)
    else:
        drag(point, -6 * 10, -4 * 10, 20, "title", trace)
        time.sleep(1.0)
    return True


def run_mini_drag(trace):
    """小窗保比必须真拖：先向外拉大，再向内压到下限。

    命中本身可能落空（热区带 6pt，按在窗外一格就是一次空点击），没出 resize 行
    就松开、按新几何重来，两次都不中记 grab-failed（工具侧未覆盖，不是产品红）。
    """
    first = latest_frame(trace, "mini")
    if not first:
        print("mac: no mini frame geometry", file=sys.stderr)
        return False
    entry = f"{first[0]}x{first[1]}"
    screen_w, _ = screen_size(trace)
    # 小窗贴工作区右沿：右沿抓不动（再往右无处可去），从左边拖、step 取负
    edge = "left" if screen_w and first[2] + first[0] >= screen_w - 2 else "right"
    sign = -1 if edge == "left" else 1
    grown = None
    for attempt in range(2):
        frame = latest_frame(trace, "mini") or first
        width, height, left, top = frame
        grab_x = left + 3 if edge == "left" else left + width - 3
        point = (grab_x, top + height // 2)
        mark = resize_count(trace)
        wc.note(trace, f"gesture=mini-drag;edge={edge};target={int(point[0])},{int(point[1])};"
                       f"from={width}x{height};attempt={attempt + 1}")
        drag(point, 6 * sign * 30, 0, 30, "grow", trace)
        time.sleep(0.9)
        if resize_count(trace) > mark:
            grown = latest_frame(trace, "mini") or frame
            break
        wc.note(trace, f"gesture=mini-drag;grab-miss;attempt={attempt + 1}")
    else:
        wc.note(trace, "gesture=mini-drag;grab-failed")
        return False
    # 压回：同一沿反向拖，量保比余量在换向后仍然恒定
    point2 = (grab_x, grown[3] + grown[1] // 2)
    drag(point2, -6 * sign * 30, 0, 30, "shrink", trace)
    time.sleep(0.9)
    after = latest_frame(trace, "mini")
    if not after:
        return False
    wc.note(trace, f"gesture-result=mini-drag;from={entry};to={after[0]}x{after[1]}")
    return True


def wait_cover(trace, since, want, timeout=8.0):
    """等 cover 落到期望值；超时返回最后观察到的那个，交给判据硬比。"""
    observed = ""
    deadline = time.time() + timeout
    while time.time() < deadline:
        observed = wc.last_cover(wc.read_rows(trace)[since:])
        if observed == want:
            return observed
        time.sleep(0.2)
    return observed


def run_press_sequence(trace, pid, steps, tag):
    """按 (按键, want) 序列施压，逐发硬比。

    每发之前都重新顶前台：窗口被别的会话抢走时键就投错地方，那会记成产品没反应。
    """
    backend = activate(trace, pid)
    wc.note(trace, f"press-activate={backend}")
    if backend == "failed":
        # 顶不到前台就是键投不到被测窗口：工具侧未覆盖（exit 3），不是产品红
        wc.note(trace, f"gesture={tag};grab-failed;reason=no-frontmost")
        return False
    for index, (send, want) in enumerate(steps):
        time.sleep(0.3)
        before = wc.last_cover(wc.read_rows(trace))
        if activate(trace, pid) == "failed":
            # 中途被别的 app 抢走且抢不回：这一发等于没按到，记未覆盖收口
            wc.note(trace, f"gesture={tag};grab-failed;reason=no-frontmost")
            return False
        wc.note(trace, f"press=round{index + 1};from={before};want={want}")
        start = len(wc.read_rows(trace))
        send()
        cover = wait_cover(trace, start, want)
        frame = latest_frame(trace) or (0, 0, 0, 0)
        wc.note(trace, f"press-result=round{index + 1};cover={cover};"
                       f"geo={frame[0]}x{frame[1]}")
        if cover != want:
            return False
        # 等落定再发下一发：连按会把多次请求挤进同一次形态切换，测不到单次路径
        time.sleep(0.5)
    return True


def run_press(trace, pid, rounds):
    """键盘反复进出小窗：走产品键位表认领的 I，不是进程内 trigger。"""
    steps = [(press_i, "normal" if index % 2 else "mini") for index in range(rounds)]
    return run_press_sequence(trace, pid, steps, "press-toggle")


def run_press_mini_key(trace, pid):
    """小窗进出后按键：换壳把 first responder 收归窗口自身，回到普通后 F 仍须进 mpv。"""
    steps = [(press_i, "mini"), (press_i, "normal"), (press_f, "fs"), (press_f, "normal")]
    return run_press_sequence(trace, pid, steps, "press-mini-key")


def zoomed_now(trace, since):
    """注入之后是否出现过覆盖态行。"""
    rows = wc.read_rows(trace)[since:]
    return any(wc.cover_of(row) in ("fs", "max") for row in rows)


def moved_since(trace, since):
    rows = wc.read_rows(trace)[since:]
    return any(row[0] == "event" and row[wc.COL_ACTION] == "move" for row in rows)


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("--scenario", required=True)
    parser.add_argument("--trace", required=True)
    parser.add_argument("--app", default=DEFAULT_APP)
    parser.add_argument("--log", default="")
    parser.add_argument("--rounds", type=int, default=0)
    parser.add_argument("--judge", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args(argv[1:])

    trace = os.path.abspath(args.trace)
    log_path = args.log or (trace + ".stderr.log")
    for path in (trace, trace + ".cmd", log_path):
        if os.path.exists(path):
            os.remove(path)

    env = dict(os.environ)
    env["OXBOW_WINTRACE_TRACE"] = trace
    # quit=1 让记录器收尾后自己退出，窗口关得干净；剧本名仍是第一段
    spec = args.scenario + ",quit=1"
    if args.rounds:
        spec += f",rounds={args.rounds}"
    env["OXBOW_WINTRACE"] = spec
    env["OXBOW_LOG_MODE"] = "1"

    log = open(log_path, "w", encoding="utf-8")
    process = subprocess.Popen([args.app], env=env, stdout=subprocess.DEVNULL, stderr=log)
    ok = True
    try:
        # 就绪等长一点：这台机器 UI 是慢的，慢启动不代表失败
        if not wc.waited(trace, lambda row: row[0] == "ready", 90):
            print("mac: no ready row", file=sys.stderr)
            return 3

        if args.scenario in UNCOVERED:
            # 先等驱动把内部步骤跑完（press-mini 会自己进小窗），再按未覆盖收尾
            marker = "await-external" if args.scenario == "press-mini" else "driver=external"
            wc.waited(trace, lambda row: row[0] == "note" and marker in row[wc.COL_DETAIL], 30)
            wc.note(trace, f"gesture={args.scenario};grab-failed;"
                           f"reason={UNCOVERED[args.scenario]}")
            wc.write_cmd(trace, "done=external")
        elif args.scenario in GESTURES:
            marker = "await-external" if args.scenario == "mini-drag" else "driver=external"
            if not wc.waited(trace,
                             lambda row: row[0] == "note" and marker in row[wc.COL_DETAIL], 60):
                print(f"mac: no {marker} note", file=sys.stderr)
                return 3
            if not accessible():
                wc.note(trace, f"gesture={args.scenario};grab-failed;reason=no-accessibility")
                wc.write_cmd(trace, "done=external")
            else:
                since = len(wc.read_rows(trace))
                if args.scenario == "mini-drag":
                    ok = run_mini_drag(trace)
                elif args.scenario == "press-toggle":
                    ok = run_press(trace, process.pid, args.rounds or 6)
                elif args.scenario == "press-mini-key":
                    ok = run_press_mini_key(trace, process.pid)
                else:
                    ok = run_title(trace, args.scenario)
                    if args.scenario == "title-drag" and not moved_since(trace, since):
                        # 合成事件能命中系统标题栏（双击真能 zoom），但拉不起 AppKit 的
                        # 窗口移动环路：窗口一格没动。工具侧做不到，记未覆盖
                        wc.note(trace, "gesture=title-drag;grab-failed;"
                                       "reason=no-move-from-synthetic-drag")
                if args.scenario == "title-dblclick" and not zoomed_now(trace, since):
                    # 系统标题栏的 zoom 不经产品，形态不翻：记未覆盖而不是判产品红
                    wc.note(trace, "gesture=title-dblclick;grab-failed;reason=no-zoom-adoption")
                wc.write_cmd(trace, f"done={'external' if ok else 'channel-failed'}")
        if not wc.waited(trace, lambda row: row[0] == "done", args.timeout):
            print("mac: no done row (timeout)", file=sys.stderr)
            return 3
    finally:
        post(LEFTUP, 0, 0)  # 任何路径补一发抬起，别把左键留在按下态
        process.terminate()
        try:
            process.wait(timeout=8)
        except subprocess.TimeoutExpired:
            process.kill()
        log.close()

    if args.judge:
        return subprocess.run([sys.executable, os.path.join(HERE, "wintrace.py"),
                               trace]).returncode
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
