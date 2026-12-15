#!/usr/bin/env python3
"""N193 外部驱动：起 mpv（真插件）、等 ready、按剧本施压或注入真指针、收尾并调判据。

外部面只用两样东西：KWin 自带脚本通道（qdbus6 + journalctl，查询与施压）与 ydotool
（真指针）。Wayland 客户端拿不到自己的全局位置，故所有坐标都来自 KWin 查询；ydotool
的虚拟设备没有 ABS 轴，故定位一律走"读 cursorPos → 算差 → 相对小步"的闭环。

用法： wintrace_drive.py --scenario press-mini [--trace /tmp/wt.csv] [--rounds 5]
"""

import argparse
import os
import subprocess
import sys
import time
import uuid

import wintrace_common as wc

# 轨迹读取、命令行写入、明细取字段与几何解析都走共用实现（见 wintrace_common）：列序一变
# 只改一处。本文件只留 KWin 通道与 ydotool 两条 Linux 侧注入通道
read_rows = wc.read_rows
write_cmd = wc.write_cmd
wait_for = wc.wait_for_row
detail_of = wc.detail_field

KWIN_TEMPLATE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "kwin_drive.js")


def base_env(session, trace):
    env = dict(os.environ)
    env.setdefault("LC_ALL", "C.UTF-8")
    env.setdefault("XDG_SESSION_TYPE", "wayland")
    env.setdefault("WAYLAND_DISPLAY", "wayland-0")
    env.setdefault("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
    env.setdefault("DBUS_SESSION_BUS_ADDRESS",
                   f"unix:path=/run/user/{os.getuid()}/bus")
    if session == "wayland":
        env.setdefault("QT_QPA_PLATFORM", "wayland")
    else:
        env.setdefault("DISPLAY", ":1")
        env.setdefault("QT_QPA_PLATFORM", "xcb")
        if "XAUTHORITY" not in env:
            for name in os.listdir(f"/run/user/{os.getuid()}"):
                if name.startswith("xauth_"):
                    env["XAUTHORITY"] = f"/run/user/{os.getuid()}/{name}"
                    break
    env["OXBOW_WINTRACE_TRACE"] = trace
    return env


def kwin(env, mode, pid, **values):
    """装载一次 KWin 脚本，只认回执里带本次 TAG 的行；失败返回 {}。"""
    tag = "WT" + uuid.uuid4().hex[:8]
    with open(KWIN_TEMPLATE, "r", encoding="utf-8") as handle:
        source = handle.read()
    source = (source.replace("__TAG__", tag).replace("__MODE__", mode)
              .replace("__PID__", str(pid)))
    for key, value in values.items():
        source = source.replace(f"__{key}__", str(value))
    path = "/tmp/wt-kwin.js"
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(source)
    subprocess.run(["qdbus6", "org.kde.KWin", "/Scripting",
                    "org.kde.kwin.Scripting.loadScript", path],
                   env=env, capture_output=True)
    subprocess.run(["qdbus6", "org.kde.KWin", "/Scripting",
                    "org.kde.kwin.Scripting.start"], env=env, capture_output=True)
    time.sleep(0.7)
    log = subprocess.run(["journalctl", "--user", "--since", "-6s", "--no-pager", "-o", "cat"],
                         env=env, capture_output=True, text=True).stdout
    for line in log.splitlines():
        if tag not in line:
            continue
        parts = line.split()
        index = parts.index(tag)
        rest = parts[index + 1:]
        if not rest:
            continue
        if rest[0] == "G" and len(rest) >= 7:
            return {"x": num(rest[2]), "y": num(rest[3]), "w": num(rest[4]),
                    "h": num(rest[5]), "active": num(rest[6]), "mode": num(rest[7]),
                    "pid": num(rest[1])}
        if rest[0] == "C" and len(rest) >= 3:
            return {"x": num(rest[1]), "y": num(rest[2])}
    return {}


def num(text):
    """KWin 的 frameGeometry 会给出小数（分数缩放 / 半像素坐标），一律取整后再用。"""
    return int(round(float(text)))


def cursor(env, pid):
    point = kwin(env, "CURSOR", pid)
    return point.get("x", 0), point.get("y", 0)


def navigate(env, pid, target_x, target_y, iterations=8, tolerance=1):
    """差值闭环：绝对定位在这套虚拟设备上不可用，只能相对小步逼近。

    边界命中要求 ±1px：容差放到 2~3px 时可能停在窗口外侧一格，点击直接落到桌面，
    表现成"手势完全没反应"，与产品缺陷撞脸。
    """
    x, y = cursor(env, pid)
    for _ in range(iterations):
        dx, dy = target_x - x, target_y - y
        if abs(dx) <= tolerance and abs(dy) <= tolerance:
            return True, x, y
        subprocess.run(["ydotool", "mousemove", "-x", str(dx), "-y", str(dy)],
                       env=env, capture_output=True)
        time.sleep(0.3)
        x, y = cursor(env, pid)
    return abs(target_x - x) <= tolerance and abs(target_y - y) <= tolerance, x, y


def mouse(env, mask):
    subprocess.run(["ydotool", "click", mask], env=env, capture_output=True)


def run_kwinpos_monitor(env, trace, pid):
    """合成器侧位置回填：内部剧本运行期间，每逢新轮（summary 落定）经 KWin 通道读一次
    合成器真几何，写进轨迹（kwinpos=round=N;x=..;y=..;w=..;h=..）。Qt 侧位置与尺寸都
    不可判，尺寸恒定与位置漂移只有这条读数能看见；位置只在剧本不经过撤最大值时判。
    结束条件：出现 done 行（剧本收口）或 120s 预算。
    """
    deadline = time.time() + 120
    seen_rounds = set()
    while time.time() < deadline:
        rows = read_rows(trace)
        if any(row[0] == "done" for row in rows):
            return
        for row in rows:
            if row[0] != "summary":
                continue
            round_no = detail_of(row, "round")
            if not round_no or round_no in seen_rounds:
                continue
            seen_rounds.add(round_no)
            geo = kwin(env, "GEO", pid)
            if geo:
                write_cmd(trace, f"kwinpos=round={round_no};x={geo['x']};y={geo['y']}"
                                 f";w={geo['w']};h={geo['h']}")
        time.sleep(0.5)


def run_press(env, trace, pid, scenario, rounds):
    """合成器施压：不碰指针，只让 KWin 改矩形；小窗起点由产品自己先建好。"""
    for index in range(rounds):
        geo = kwin(env, "GEO", pid)
        if not geo:
            print("press: geometry query failed", file=sys.stderr)
            return False
        width = max(geo["w"] - 40, 200) if index % 2 == 0 else geo["w"] + 40
        height = max(geo["h"] - 30, 150) if index % 2 == 0 else geo["h"] + 30
        write_cmd(trace, f"press=round{index + 1};ask={width}x{height};from={geo['w']}x{geo['h']}")
        kwin(env, "PRESS", pid, X=geo["x"], Y=geo["y"], W=width, H=height)
        time.sleep(0.9)
        after = kwin(env, "GEO", pid)
        if after:
            write_cmd(trace, f"press-result=round{index + 1};geo={after['w']}x{after['h']}")
    return True


def resize_rows(trace):
    return sum(1 for row in read_rows(trace)
               if row[0] == "event" and row[wc.COL_ACTION] == "resize")


def screen_size(trace):
    """ready 行的 screen_geo 给出可用屏尺寸；读不到就按 0 处理（调用方退回右边沿）。"""
    for row in wc.rows_of(read_rows(trace), "ready"):
        size = wc.parse_size(row[wc.COL_SCREEN_GEO]) if len(row) > wc.COL_SCREEN_GEO else None
        if size:
            return size
    return 0, 0


def drag_edge(env, trace, pid, geo, width_step, steps, tag, edge="right"):
    """按住一条边沿拖；按钮不松就不能重新导航（边沿跟着手势走）。

    抓取命中本身不稳定：±1px 之差就可能落进客户区或者落到桌面，表现成"手势完全没反应"。
    故按下先走一段，看有没有真出 resize 行，没出就松开重来（最多三次）。

    命中点一律往窗内缩 1 像素：无框窗的合成器 frameGeometry 比可见面大一圈，最外侧那一列
    落在外扩区里，指针在那里既不进客户区、也不进合成器边框（按 `x+w-1` 实测 grab-miss）。

    `width_step` 是每次移动让**宽度**变化的像素数，左右两边的指针方向由 `edge` 定，
    故同一个符号在两边都表示"变宽/变窄"，调用侧不必自己翻符号。

    窗口贴住屏幕右边时右沿的抓取区落在屏外，指针够不到——这时改从左沿拖。
    """
    dx = width_step if edge == "right" else -width_step
    for attempt in range(3):
        if edge == "left":
            target_x = geo["x"] + 1
        else:
            target_x = geo["x"] + geo["w"] - 2
        target_y = geo["y"] + geo["h"] // 2
        # 指针停在边沿上时合成器不会再发一次"进入边沿"，按下就抓不到：先退进窗内再压回去。
        # 上一手势结束的位置正是这条边，故这一步不能省
        navigate(env, pid, target_x + (-40 if edge == "right" else 40), target_y)
        ok, x, y = navigate(env, pid, target_x, target_y, iterations=12, tolerance=0)
        if not ok:
            write_cmd(trace, f"gesture={tag};align=False;at={x},{y};attempt={attempt + 1}")
            geo = kwin(env, "GEO", pid) or geo
            continue
        time.sleep(0.25)  # 停稳再按：悬停不足时合成器还没认成"边框抓取"
        mark = resize_rows(trace)
        mouse(env, "0x40")
        subprocess.run(["ydotool", "mousemove", "-x", str(dx), "-y", "0"],
                       env=env, capture_output=True)
        time.sleep(0.25)
        if resize_rows(trace) == mark:  # 没抓到：松开，查一次最新几何再来
            mouse(env, "0x80")
            write_cmd(trace, f"gesture={tag};grab-miss;target={target_x},{target_y};"
                             f"attempt={attempt + 1}")
            geo = kwin(env, "GEO", pid) or geo
            continue
        write_cmd(trace, f"gesture={tag};edge={edge};target={target_x},{target_y};align=True;"
                        f"from={geo['w']}x{geo['h']};step={dx};attempt={attempt + 1}")
        try:
            for step in range(steps):
                # 真拖拽不会匀速到底：三分之一处故意停顿一拍，专门量"松手前停一下"会不会换轴
                if step == steps // 3:
                    write_cmd(trace, f"drag-hold={tag};after={step}")
                    time.sleep(0.35)
                subprocess.run(["ydotool", "mousemove", "-x", str(dx), "-y", "0"],
                               env=env, capture_output=True)
                time.sleep(0.02)
                if step % 8 == 0:
                    write_cmd(trace, f"drag-step={step + 1}")
        finally:
            mouse(env, "0x80")  # 任何路径都松开
        time.sleep(0.8)
        after = kwin(env, "GEO", pid)
        if after:
            write_cmd(trace, f"gesture-result={tag};from={geo['w']}x{geo['h']};"
                             f"to={after['w']}x{after['h']}")
            return after
    write_cmd(trace, f"gesture={tag};grab-failed")
    return None


def run_drag(env, trace, pid):
    """小窗保比必须真拖：先向外拉大，再向内压到下限——两次都看逐帧比例与落点。"""
    geo = kwin(env, "GEO", pid)
    if not geo:
        print("drag: geometry query failed", file=sys.stderr)
        return False
    screen_w, _ = screen_size(trace)
    # 贴住屏幕右边（留不出抓取区）就改从左边拉大：两边的宽度语义相同，指针够得着才测得成
    grow_edge = "left" if screen_w and geo["x"] + geo["w"] >= screen_w - 2 else "right"
    grown = drag_edge(env, trace, pid, geo, 6, 30, "grow", grow_edge)
    if not grown:
        return False
    # 压小固定从左沿：右沿在拉大落定之后再按抓不到（光标退回窗内再压回也没解锁，Linux 实测
    # grab-miss 且窗口一格不动），左沿同一次运行里一次就抓到
    shrunk = drag_edge(env, trace, pid, grown, -12, 40, "shrink", "left")
    if not shrunk:
        return False
    if shrunk["w"] > grown["w"]:
        print("drag: shrink did not shrink", file=sys.stderr)
        return False
    return True


def run_title(env, trace, pid, mode):
    geo = kwin(env, "GEO", pid)
    if not geo:
        return False
    target_x = geo["x"] + geo["w"] // 2
    target_y = geo["y"] + 14
    ok, _, _ = navigate(env, pid, target_x, target_y)
    write_cmd(trace, f"gesture={mode};target={target_x},{target_y};align={ok}")
    if not ok:
        return False
    if mode == "title-dblclick":
        mouse(env, "0xC0")
        time.sleep(0.08)
        mouse(env, "0xC0")
    else:
        mouse(env, "0x40")
        try:
            for _ in range(10):
                subprocess.run(["ydotool", "mousemove", "-x", "-12", "-y", "-8"],
                               env=env, capture_output=True)
                time.sleep(0.02)
        finally:
            mouse(env, "0x80")
    time.sleep(0.9)
    return True


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("--scenario", required=True)
    parser.add_argument("--trace", default="/tmp/wt-external.csv")
    parser.add_argument("--mpv", default="mpv")
    parser.add_argument("--config-dir", default="/tmp/wt-mpv-config")
    parser.add_argument("--plugin",
                        default=os.path.expanduser("~/oxbow-build-wintrace/oxbowcore.so"))
    parser.add_argument("--session", choices=("wayland", "x11"), default="wayland")
    parser.add_argument("--rounds", type=int, default=0)
    parser.add_argument("--judge", action="store_true")
    args = parser.parse_args(argv[1:])

    # 软链目标缺席时判据认不出插件目录，ini 会静默改落用户配置目录，先指名失败
    if not os.path.exists(args.plugin):
        print(f"drive: plugin not found: {args.plugin}", file=sys.stderr)
        return 2
    plugin_dir = os.path.join(args.config_dir, "scripts", "oxbow")
    os.makedirs(plugin_dir, exist_ok=True)
    link = os.path.join(plugin_dir, "main.so")
    if os.path.lexists(link):
        os.remove(link)
    os.symlink(args.plugin, link)

    # 轨迹与命令行都是会话态：残留的 .cmd 会在新会话首拍被整体重放（含上轮的 done）
    for path in (args.trace, args.trace + ".cmd"):
        if os.path.exists(path):
            os.remove(path)
    env = base_env(args.session, args.trace)
    env["OXBOW_WINTRACE"] = args.scenario
    proc = subprocess.Popen([args.mpv, f"--config-dir={args.config_dir}", "--idle",
                             "--force-window", "--vo=gpu"],
                            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ready = wait_for(args.trace, lambda row: row[0] == "ready", 20)
        if not ready:
            print("drive: no ready row", file=sys.stderr)
            return 3
        pid = proc.pid
        if args.scenario in ("press-mini", "mini-drag"):
            wait_for(args.trace, lambda row: row[0] == "note"
                     and "await-external" in row[wc.COL_DETAIL], 20)

        rounds = args.rounds or (5 if args.scenario == "press-mini" else 3)
        ok = True
        if args.scenario in ("press-mini", "press-cover"):
            ok = run_press(env, args.trace, pid, args.scenario, rounds)
        elif args.scenario == "mini-drag":
            ok = run_drag(env, args.trace, pid)
        elif args.scenario in ("title-drag", "title-dblclick"):
            ok = run_title(env, args.trace, pid, args.scenario)
        else:
            # 内部剧本：进程内驱动自己跑，这里只做合成器位置回填
            run_kwinpos_monitor(env, args.trace, pid)
            ok = True
        write_cmd(args.trace, f"done={'external' if ok else 'channel-failed'}")
        wait_for(args.trace, lambda row: row[0] == "done", 10)
    finally:
        mouse(env, "0x80")
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    if args.judge:
        return subprocess.run([sys.executable,
                               os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                            "wintrace.py"), args.trace]).returncode
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
