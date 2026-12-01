#!/usr/bin/env python3
"""wintrace 三件套共用的轨迹读取与命令行写入。

驱动脚本（wintrace_drive.py / wintrace_win.py）与判据脚本（wintrace.py）都读同一份
CSV、都往 `<trace>.cmd` 写命令，故把"行怎么读、几何怎么解、命令行怎么写"收在这里——
列序一变只改一处。平台侧只留各自的注入原语（KWin 通道 + ydotool / Win32 SendInput），
那些不共享，也不该共享。

列索引按 `wintrace.py` 的 HEADER 定死（28 列）；任何脚本读到列数不符的行即视为残行丢掉。
"""

import os
import time

# 行型与关键列（与 wintrace.py 的 HEADER 同序）
COL_EPOCH_MS = 1
COL_BEAT = 3
COL_SCENARIO = 4
COL_ROUND = 5
COL_STEP = 6
COL_ACTION = 7
COL_WANT = 9
COL_COVER = 12
COL_QT_STATE = 13
COL_GEO = 14
COL_SCREEN_GEO = 17
COL_SPONTANEOUS = 19
COL_NAT_ZOOMED = 21
COL_DETAIL = 27
COLUMN_COUNT = 28


def read_rows(path):
    """按行读轨迹；不解析引号（记录器写出的字段里没有逗号分隔的文本）。"""
    if not os.path.exists(path):
        return []
    with open(path, "r", encoding="utf-8", newline="") as handle:
        return [line.rstrip("\n").split(",") for line in handle if line.strip()]


def rows_of(rows, kind):
    return [row for row in rows if row and row[0] == kind]


def wait_for_row(path, predicate, timeout=20.0, interval=0.2):
    """轮询到第一条满足谓词的行为止；超时返回 None。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        for row in read_rows(path):
            if predicate(row):
                return row
        time.sleep(interval)
    return None


def waited(path, predicate, timeout=20.0, interval=0.2):
    return wait_for_row(path, predicate, timeout, interval) is not None


def write_cmd(path, line):
    """命令行文件是会话态：与会话开始前一起删，残留的上一轮 done 会被新会话重放。"""
    with open(path + ".cmd", "a", encoding="utf-8") as handle:
        handle.write(line.rstrip("\n") + "\n")


def note(path, line):
    write_cmd(path, line)


def detail_field(row, key):
    """取 detail 列（最后一列）里的 `key=value`；裸 `key` 视为真值 1。"""
    if not row or len(row) <= COL_DETAIL:
        return ""
    for item in row[COL_DETAIL].split(";"):
        if item.startswith(key + "="):
            return item[len(key) + 1:]
        if item == key:
            return "1"
    return ""


def parse_geo(text):
    """`WxH+X+Y` → `(w, h, x, y)`；解不出返回 None。位置分量是否可信由调用点定。"""
    if not text:
        return None
    head, _, pos = text.partition("+")
    size, _, _ = head.partition("+")
    try:
        width, height = size.lower().split("x")
        x, y = pos.split("+") if "+" in pos else ("0", "0")
        return int(width), int(height), int(x), int(y)
    except ValueError:
        return None


def parse_size(text):
    """只要尺寸分量（位置在合成器独占平台上是假空间，判据一律不信）。"""
    geo = parse_geo(text)
    return (geo[0], geo[1]) if geo else None


def cover_of(row):
    return row[COL_COVER] if row and len(row) > COL_COVER else ""


def last_cover(rows):
    for row in reversed(rows):
        if len(row) > COL_COVER and row[COL_COVER] in ("normal", "mini", "max", "fs"):
            return row[COL_COVER]
    return ""
