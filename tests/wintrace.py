#!/usr/bin/env python3
"""N193 硬判据：一条 CSV 进，退出码出。

只判六条可证明谓词（行集完整、落定、末态尺寸守恒、cover==want、保比与逐轮不累），
按通道分级——手势类没有落定概念，只查 note+event 成对行。软判据不在这里，留给复核者。

用法： wintrace.py <trace.csv> [--quiet]
退出码： 0 绿，1 红
"""

import csv
import sys

HEADER = (
    "row,epoch_ms,t_ms,beat,scenario,round,step,action,arg,want,raw_geo,source,cover,"
    "qt_state,geo,frame_geo,normal_geo,screen_geo,dpr,spontaneous,minimized,"
    "nat_zoomed,nat_showcmd,nat_rcnormal,nat_netwm,nat_frame_extent,video,detail"
).split(",")

STEP_TIMEOUT_MS = 4000
RATIO_TOLERANCE_PX = 1
EXTERNAL_PREFIXES = ("press-", "mini-drag", "title-drag", "title-dblclick")


def parse_geo(text):
    """WxH+X+Y -> (w, h)；解不出返回 None。位置分量不参与硬判据。"""
    if not text:
        return None
    window, _, rest = text.partition("x")
    height, _, _pos = rest.partition("+")
    try:
        return int(window), int(height)
    except ValueError:
        return None


def load(path):
    with open(path, "r", encoding="utf-8", newline="") as handle:
        reader = csv.reader(handle)
        header = next(reader, None)
        rows = [row for row in reader if row and len(row) == len(HEADER)]
    return header, rows


def check(rows):
    problems = []
    if not rows:
        return ["empty-trace"]

    kinds = [row[0] for row in rows]
    scenario = rows[0][4] if rows else ""
    external = scenario.startswith(EXTERNAL_PREFIXES)

    for kind, label in (("session", "session 行缺失"), ("ready", "ready 行缺失"),
                        ("done", "done 行缺失")):
        if kinds.count(kind) != 1:
            problems.append(f"{label}（{kind}={kinds.count(kind)}）")
    for kind in ("no-event", "timeout", "abort"):
        if kind in kinds:
            details = [row[27] for row in rows if row[0] == kind]
            problems.append(f"{kind} 行 {len(details)} 条：{';'.join(details[:3])}")

    # 手势类：没有 request/settle，改用 note+event 成对行；硬判据换成"真落到了窗口"
    # 与"拖动过程中保比不破"——余量 c = h - w/ratio 是视频区固定预留的高，拖动时它必须
    # 恒定，这一个数就同时管住了"保比"和"逐帧写回不抖"
    if external:
        if kinds.count("event") < 1 or kinds.count("note") < 1:
            problems.append("手势剧本缺 event/note 行")
            return problems
        ratio = None
        for row in rows:
            try:
                ratio = float(row[26])
                break
            except ValueError:
                continue
        resizes = [row for row in rows if row[0] == "event" and row[7] == "resize"]
        # 只认手势下发之后的 move：启动装配本身也会产生一串 move/resize，混进来就是假绿
        gesture_ms = 0
        for row in rows:
            if row[0] == "note" and row[27].startswith("gesture=") \
                    and "grab-" not in row[27]:
                gesture_ms = int(row[1])
                break
        moves = [row for row in rows
                 if row[0] == "event" and row[7] == "move" and int(row[1]) > gesture_ms]
        if scenario == "mini-drag" and len(resizes) < 10:
            problems.append(f"拖拽未落到窗口（resize 事件 {len(resizes)} 条）")
        if scenario == "title-drag" and not moves:
            problems.append("标题栏拖动未生效（没有 move 事件）")
        if scenario == "title-dblclick" and not any(
                row[12] in ("fs", "max") for row in rows if row[0] == "event"):
            problems.append("标题栏双击未生效（cover 没进覆盖态）")
        if ratio:
            # 一拍落两行：合成器给的 raw configure（spontaneous=1）与产品保比写回的那一下
            # （spontaneous=0）。保比说的是后者，只取程序性写回，且同拍只留最后一行
            last_by_beat = {}
            for row in resizes:
                if row[19] != "0":
                    continue
                size = parse_geo(row[14])
                if size and row[12] == "mini":
                    last_by_beat[row[2]] = size
            residuals = [size[1] - size[0] / ratio for size in last_by_beat.values()]
            if residuals:
                spread = max(residuals) - min(residuals)
                if spread > 2:
                    problems.append(f"拖动中保比破了：余量 {min(residuals):.1f}.."
                                    f"{max(residuals):.1f}px 摆动 {spread:.1f}px")
        for row in rows:
            if row[0] != "note" or not row[27].startswith("gesture-result"):
                continue
            fields = dict(item.split("=", 1) for item in row[27].split(";") if "=" in item)
            if fields.get("from") and fields.get("from") == fields.get("to"):
                problems.append(f"手势 {fields.get('gesture-result', '?')} 位移未保留"
                                f"（末态回到起点 {fields['from']}）")
        return problems

    requests = [row for row in rows if row[0] == "request"]
    settles = [row for row in rows if row[0] == "settle"]
    if not requests:
        problems.append("没有任何 request 行")
        return problems
    if len(settles) != len(requests):
        problems.append(f"request/settle 不成对（{len(requests)}/{len(settles)}）")

    # 已在目标态的步没有动作、也就没有事件，落定是"照现状收口"，不要求跨拍
    noops = set()
    for row in rows:
        if row[0] == "note" and row[27].startswith("no-op;"):
            fields = dict(item.split("=", 1) for item in row[27].split(";") if "=" in item)
            noops.add((fields.get("step"), fields.get("want")))

    settle_cursor = 0
    for request in requests:
        while settle_cursor < len(settles) and (
                int(settles[settle_cursor][1]) < int(request[1])):
            settle_cursor += 1
        if settle_cursor >= len(settles):
            problems.append(f"step{request[6]} 缺 settle 行")
            continue
        settle = settles[settle_cursor]
        settle_cursor += 1
        elapsed = int(settle[2]) - int(request[2])
        if elapsed > STEP_TIMEOUT_MS:
            problems.append(f"step{request[6]} 落定超时 {elapsed}ms")
        if int(settle[3]) <= int(request[3]) and (request[6], request[9]) not in noops:
            problems.append(f"step{request[6]} 落定未跨拍（beat {request[3]}->{settle[3]}）")
        want, cover = request[9], settle[12]
        if want and cover and want != cover:
            problems.append(f"step{request[6]} cover={cover} 与 want={want} 不等")

    ready = next((row for row in rows if row[0] == "ready"), None)
    initial = parse_geo(ready[14]) if ready else None
    # 末态尺寸守恒只对"收在普通态"的剧本成立；收在 max / fs 的剧本末态本来就该变
    last_settle = None
    for row in rows:
        if row[0] == "settle":
            last_settle = row
    if initial and last_settle and last_settle[9] == "normal":
        last_geo = parse_geo(last_settle[14])
        if last_geo and last_geo != initial:
            problems.append(f"末态尺寸 {last_geo[0]}x{last_geo[1]} != 初态 "
                            f"{initial[0]}x{initial[1]}")

    drift_by_round = {}
    for row in rows:
        if row[0] != "summary":
            continue
        fields = dict(item.split("=", 1) for item in row[27].split(";") if "=" in item)
        try:
            dx, dy = int(fields.get("dx", 0)), int(fields.get("dy", 0))
        except ValueError:
            continue
        if abs(dx) > RATIO_TOLERANCE_PX or abs(dy) > RATIO_TOLERANCE_PX:
            problems.append(f"round{fields.get('round', '?')} 逐差 {dx}/{dy} 超 1px")
        drift_by_round[int(fields.get("round", 0))] = (dx, dy)

    same_sign_run = 0
    previous_sign = 0
    for round_index in sorted(drift_by_round):
        dx, dy = drift_by_round[round_index]
        sign = 1 if dx > 0 else (-1 if dx < 0 else 0)
        if sign and sign == previous_sign:
            same_sign_run += 1
            if same_sign_run >= 2:
                problems.append(f"round{round_index} 尺寸单向累积")
        else:
            same_sign_run = 0
        previous_sign = sign

    return problems


def uncovered(rows):
    """手势没落到窗口 = 未覆盖，不是通过也不是失败（与《验收》的 exit 3 同口径）。"""
    return [row[27] for row in rows
            if row[0] == "note" and row[27].startswith("gesture=")
            and "grab-failed" in row[27]]


def main(argv):
    if len(argv) < 2:
        print("usage: wintrace.py <trace.csv> [--quiet]")
        return 2
    path = argv[1]
    quiet = "--quiet" in argv[2:]
    header, rows = load(path)
    if header != HEADER:
        print("header-mismatch")
        return 1
    missing = uncovered(rows)
    if missing:
        print("UNCOVERED 手势未落到窗口：" + ";".join(missing))
        return 3
    problems = check(rows)
    if not quiet:
        counts = {}
        for row in rows:
            counts[row[0]] = counts.get(row[0], 0) + 1
        print("rows: " + " ".join(f"{k}={v}" for k, v in sorted(counts.items())))
        scenario = rows[0][4] if rows else "?"
        print(f"scenario: {scenario}")
    for problem in problems:
        print("RED " + problem)
    if problems:
        return 1
    if not quiet:
        print("GREEN")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
