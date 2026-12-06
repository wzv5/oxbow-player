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
        # 换壳那一拍的过渡尺寸落在 gesture= 之前，不属本次手势
        gesture_resizes = [row for row in resizes if int(row[1]) > gesture_ms]
        if scenario == "mini-drag" and len(gesture_resizes) < 10:
            problems.append(f"拖拽未落到窗口（resize 事件 {len(gesture_resizes)} 条）")
        if scenario == "title-drag" and not moves:
            problems.append("标题栏拖动未生效（没有 move 事件）")
        if scenario == "title-dblclick" and not any(
                row[12] in ("fs", "max") for row in rows if row[0] == "event"):
            problems.append("标题栏双击未生效（cover 没进覆盖态）")
        if scenario.startswith("press-"):
            # 键盘 / 指针施压：每次施压落 note（want）与结果行（cover），逐对硬比。
            # 这是“点了没反应”类缺陷唯一能自动咬住的地方——末态看着正常也说明不了
            # 中间每一次都生效
            wants, got = {}, {}
            for row in rows:
                if row[0] != "note":
                    continue
                head, _, rest = row[27].partition(";")
                fields = dict(item.split("=", 1) for item in rest.split(";") if "=" in item)
                if head.startswith("press="):
                    wants[head.split("=", 1)[1]] = fields.get("want", "")
                elif head.startswith("press-result="):
                    got[head.split("=", 1)[1]] = fields.get("cover", "")
            if not wants:
                problems.append("施压剧本没有 press 记录")
            for round_no, want in wants.items():
                cover = got.get(round_no)
                if cover is None:
                    problems.append(f"第 {round_no} 次施压没有结果行")
                elif cover != want:
                    problems.append(f"第 {round_no} 次施压后 cover={cover} ≠ 期望 {want}")
        if ratio and not scenario.startswith("press-"):
            # 施压剧本没有拖动，启动与换壳产生的 mini resize 行会混进样本
            # 一拍落两行：合成器给的 raw configure（spontaneous=1）与产品保比写回的那一下
            # （spontaneous=0）。保比说的是后者，只取程序性写回；分组键用 beat（row[3]），
            # 同拍只留最后一行。Windows 没有合成器那一拍：Qt 的 resize 全部带 spontaneous=1，
            # 此时退回全取——否则这条判据在 Windows 上恒为“无样本”，保比破了也判绿
            programmatic = [row for row in gesture_resizes
                            if row[19] == "0" and row[12] == "mini"]
            pool = programmatic or [row for row in gesture_resizes if row[12] == "mini"]
            last_by_beat = {}
            for row in pool:
                size = parse_geo(row[14])
                if size:
                    last_by_beat[row[3]] = size
            residuals = [size[1] - size[0] / ratio for size in last_by_beat.values()]
            if residuals:
                spread = max(residuals) - min(residuals)
                if spread > 2:
                    problems.append(f"拖动中保比破了：余量 {min(residuals):.1f}.."
                                    f"{max(residuals):.1f}px 摆动 {spread:.1f}px")
            elif any(row[12] == "mini" for row in resizes):
                # 轨迹里本有 mini 行却一条样本都没留下：取样点被排空，按无样本报红，不静默判绿
                problems.append("拖动中保比无样本（gesture= 之后的 mini resize 行被排空）")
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

    # burst 步的预期末态由末发给出：连发的每一发都被接受（旧计划由代次作废、以新请求为
    # 准），所以最终态必须是最后一次请求落到的形态，而不是首发
    burst_last = {}
    for row in rows:
        if row[0] == "note" and row[27].startswith("burst-last="):
            burst_last[row[6]] = row[27].split("=", 1)[1]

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
        if want == "burst":
            want = burst_last.get(request[6], "")
            if not want:
                problems.append(f"step{request[6]} 缺 burst-last 注释行")
            # 每一发都必须真翻形态：请求一律被接受、旧计划按代次作废，相邻两发落到的
            # 形态不得相同（相同即"点了没反应"，正是本剧本要咬住的失效）
            shots = sorted((int(row[27].split("=", 1)[1].split(";")[0]), row[12])
                           for row in rows
                           if row[0] == "note" and row[6] == request[6]
                           and row[27].startswith("burst="))
            if len(shots) < 2:
                problems.append(f"step{request[6]} 连发记录不足（{len(shots)} 发）")
            for idx in range(1, len(shots)):
                if shots[idx][1] == shots[idx - 1][1]:
                    problems.append(
                        f"step{request[6]} 第 {shots[idx][0]} 发未翻形态（仍 {shots[idx][1]}）")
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

    # 位置判读：Qt 侧位置是假空间（不可判），真位置只在合成器侧——外部驱动每轮经
    # KWin 通道读 frameGeometry 落 note（kwinpos=round=N;x=..;y=..）。样本轮间只读一次，
    # 落上过渡的读数不可靠，故位置只判“同一尺寸组内是否挪动”、尺寸改判产品侧 settle 行
    # （同一形态跨轮尺寸必须恒等，确定性读数、无采样竞态）。换形态本来就会换位置
    # （小窗 938,389 / 全屏 0,0），拿首个样本做基准会把合法切换判成漂移。
    # 经过撤最大化的剧本不判位置：撤最大化之后的尺寸写会让 KWin 把窗口按固定偏移重摆。
    positions_by_size = {}
    for row in rows:
        if row[0] != "note" or not row[27].startswith("kwinpos="):
            continue
        # 首段是 "kwinpos=round=N"，前缀吃掉了 round 的键名，先剥前缀再拆字段
        payload = row[27].split("=", 1)[1]
        fields = dict(item.split("=", 1) for item in payload.split(";") if "=" in item)
        try:
            size = (int(fields["w"]), int(fields["h"]))
            pos = (int(fields["x"]), int(fields["y"]))
        except (KeyError, ValueError):
            continue
        positions_by_size.setdefault(size, set()).add(pos)

    sizes_by_cover = {}
    for row in rows:
        if row[0] != "settle":
            continue
        cover = row[12]
        geo = parse_geo(row[14])
        if cover and geo:
            sizes_by_cover.setdefault(cover, set()).add(geo)
    for cover, sizes in sizes_by_cover.items():
        if len(sizes) > 1:
            problems.append(f"{cover} 尺寸跨轮不恒定：{';'.join(f'{w}x{h}' for w, h in sorted(sizes))}")

    # 外框守恒不等于分栏守恒：全屏期列表从 splitter 摘下再挂回，尺寸可能被按 sizeHint
    # 重排成"视频区变宽、列表变窄"，外框仍是 823，只有 pane 宽能看出来。普通态收尾的
    # 轮末分栏必须与轮首、首轮末态逐像素相等
    pane_sets = {}
    for row in rows:
        if row[0] != "summary" or row[12] != "normal":
            continue
        fields = dict(item.split("=", 1) for item in row[27].split(";") if "=" in item)
        panes, entry = fields.get("panes"), fields.get("entry-panes")
        if not panes or not entry:
            continue
        # 列表收起时 panes 恒 "<视频宽>/0"，轮首轮末相等也会判绿；这里的样本必须真测到分栏
        if panes.endswith("/0") or entry.endswith("/0"):
            problems.append(f"round{row[5]} 分栏收起（轮首 {entry} → 轮末 {panes}），分栏无样本")
            continue
        if panes != entry:
            problems.append(f"round{row[5]} 分栏在轮内被改写：轮首 {entry} → 轮末 {panes}")
        pane_sets.setdefault(panes, []).append(row[5])
    if len(pane_sets) > 1:
        detail = ";".join(f"round{','.join(rounds)}={panes}"
                          for panes, rounds in sorted(pane_sets.items()))
        problems.append(f"分栏跨轮不恒定：{detail}")

    # Windows 探针回填（nat_zoomed 只在实体探针拿到时非空）：产品形态与原生窗口态必须
    # 一致。只看 cover 会把“自称最大化、原生仍是普通”判绿——fs 从小窗来源退出回最大化
    # 正是这样漏掉的（原生只铺了工作区矩形，IsZoomed=0，随后还原一步既无事件也无动作）。
    for row in rows:
        if row[0] not in ("settle", "summary"):
            continue
        cover, zoomed = row[12], row[21]
        # `-1` 是探针“拿不到”的哨兵（Linux / 启动首拍都会给），不是原生态读数
        if zoomed in ("", "-1"):
            continue
        where = f"round{row[5]} step{row[6]}"
        if cover == "max" and zoomed != "1":
            problems.append(f"{where} 自称最大化而原生 IsZoomed={zoomed}")
        if cover in ("normal", "mini") and zoomed != "0":
            problems.append(f"{where} 自称 {cover} 而原生 IsZoomed={zoomed}")

    # 经过撤最大化的剧本不判位置（scenario 列每行都带，不必回 ready 行再解析一次——
    # 覆盖成空串会让含 max 的剧本重新开始判位置，那正是变更记录 11 排除的误红）
    if "max" not in scenario and "cover" not in scenario:
        for size, positions in sorted(positions_by_size.items()):
            if len(positions) > 1:
                spots = ";".join(f"{x},{y}" for x, y in sorted(positions))
                problems.append(
                    f"合成器位置在 {size[0]}x{size[1]} 下逐轮挪动：{spots}")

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
