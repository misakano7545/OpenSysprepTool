#!/usr/bin/env python3
"""verify_ui_pixels.py —— 运行页 / 完成页的渲染像素回归

用法:
    python tests/integration/verify_ui_pixels.py <ospt.exe>
    python tests/integration/verify_ui_pixels.py --shots <前缀>

--ui-shot 把七页各截一张 800x540 的 24 位 BMP（page-0..page-6.bmp）。这里对
page-5（运行）与 page-6（完成）读像素做断言：
    - 该画的画了：转圈配色、进度条、居中说明、右对齐标签、三个按钮的文案
    - 默认隐藏的没露出来：成功/失败图位、成功/失败文案行
    - 控件矩形取自 docs/sc_layout/TSCMF.json（页面设计坐标 + 页面容器原点 0,107）
--shots 用来验收虚拟机真屏抓回来的同名 BMP（如 Win7 的 theme-5.bmp）。

BMP 解析用纯 Python（只认 24 位未压缩，正好是 ospt 写出的格式）。
"""

from __future__ import annotations

import json
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
LAYOUT = os.path.join(REPO, "docs", "sc_layout", "TSCMF.json")

# 页面容器（OSPSPagePanel）在整窗里的位置：800x398 @ (0, 107)
PAGE_TOP = 107
WHITE = (255, 255, 255)
ACCENT = (47, 111, 208)          # 运行页转圈圆弧（skin 里 Pic_RunGif 的画笔色）
BAR_BG = (238, 241, 245)         # 进度条底色（PBM_SETBKCOLOR）
BUTTON_TEXT = (89, 89, 89)       # 按钮文字色（SC 实拍：全窗正文/按钮统一 89,89,89）

_checks = 0
_failures: list[str] = []


def _say(text: str = "") -> None:
    print(text, flush=True)


def section(title: str) -> None:
    _say("")
    _say(f"== {title} ==")


def check(name: str, ok: bool, detail: str = "") -> bool:
    global _checks
    _checks += 1
    if ok:
        _say(f"  PASS  {name}")
    else:
        _say(f"  FAIL  {name}" + (f"  [{detail}]" if detail else ""))
        _failures.append(name)
    return ok


class Bmp:
    """只支持 24 位未压缩 BMP；biHeight 正负两种行序都认。"""

    def __init__(self, path: str) -> None:
        with open(path, "rb") as handle:
            self.data = handle.read()
        if len(self.data) < 54 or self.data[0:2] != b"BM":
            raise ValueError("不是 BMP 文件")
        self.pixel_offset = struct.unpack_from("<I", self.data, 10)[0]
        self.width = struct.unpack_from("<i", self.data, 18)[0]
        raw_height = struct.unpack_from("<i", self.data, 22)[0]
        self.top_down = raw_height < 0
        self.height = abs(raw_height)
        bit_count = struct.unpack_from("<H", self.data, 28)[0]
        compression = struct.unpack_from("<I", self.data, 30)[0]
        if bit_count != 24 or compression != 0:
            raise ValueError(f"只支持 24 位未压缩 BMP（实际 {bit_count} 位 / 压缩 {compression}）")
        self.row_bytes = ((self.width * 3 + 3) // 4) * 4

    def pixel(self, x: int, y: int) -> tuple[int, int, int]:
        row = y if self.top_down else self.height - 1 - y
        offset = self.pixel_offset + row * self.row_bytes + x * 3
        b, g, r = self.data[offset], self.data[offset + 1], self.data[offset + 2]
        return (r, g, b)

    def count_color(self, rect: tuple[int, int, int, int], color: tuple[int, int, int]) -> int:
        x0, y0, x1, y1 = rect
        return sum(
            1 for y in range(y0, y1) for x in range(x0, x1) if self.pixel(x, y) == color
        )

    def ink_bbox(self, rect: tuple[int, int, int, int], threshold: int = 700):
        """非白墨迹的外接框：返回 (min_x, min_y, max_x, max_y, count)，无墨迹返回 None。"""
        x0, y0, x1, y1 = rect
        pts = [
            (x, y)
            for y in range(y0, y1)
            for x in range(x0, x1)
            if sum(self.pixel(x, y)) < threshold
        ]
        if not pts:
            return None
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        return (min(xs), min(ys), max(xs), max(ys), len(pts))


def dfm_fields(root: dict, sheet: str) -> dict[str, dict]:
    """取某张页签的直接子控件（Pan_End/Pan_Work 的子控件）按名字建表。"""
    prefix = f"Scmf/Page_mf/{sheet}/"
    table: dict[str, dict] = {}
    for row in root["controls"]:
        path = row.get("path", "")
        if not path.startswith(prefix):
            continue
        rest = path[len(prefix):]
        # Pan_* 下的直接子控件：路径只剩 "Pan_X/控件名" 两段
        if rest.count("/") == 1:
            table[row["name"]] = row
    return table


def cell(row: dict, with_origin: bool = True) -> tuple[int, int, int, int]:
    left = int(row["left"])
    top = int(row["top"]) + (PAGE_TOP if with_origin else 0)
    return (left, top, left + int(row["width"]), top + int(row["height"]))


def _default_ospt() -> str:
    for relative in ("build/bin/Release/ospt.exe", "build/bin/ospt.exe"):
        candidate = os.path.join(REPO, *relative.split("/"))
        if os.path.isfile(candidate):
            return candidate
    return os.path.join(REPO, "build", "bin", "Release", "ospt.exe")


def capture(ospt: str) -> tuple[str, str]:
    work = tempfile.mkdtemp(prefix="ospt-ui-pixels-")
    prefix = os.path.join(work, "page")
    completed = subprocess.run(
        [ospt, "--ui-shot", prefix], capture_output=True, timeout=180, check=False
    )
    output = (completed.stdout + completed.stderr).decode("utf-8", "replace")
    if completed.returncode != 0:
        check("--ui-shot 退出码 0", False, f"exit={completed.returncode} {output[-200:]}")
    return prefix, output


def check_run_page(bmp: Bmp, fields: dict[str, dict]) -> None:
    section("运行页（page-5）: 转圈 + 两条进度条 + 居中说明 + 右对齐标签")
    check("运行页截图 800x540", (bmp.width, bmp.height) == (800, 540), f"{bmp.width}x{bmp.height}")

    # 转圈：DFM 矩形 (347,104) 100x100 → 整窗 (347,211)-(447,311)
    spin = cell(fields["Pic_RunGif"])
    spin_ink = bmp.count_color(spin, ACCENT)
    check("Pic_RunGif 圆弧画出来了（配色像素 >= 1000）", spin_ink >= 1000, str(spin_ink))
    outside = 0
    for y in range(PAGE_TOP, 505):
        for x in range(800):
            if bmp.pixel(x, y) == ACCENT and not (spin[0] <= x < spin[2] and spin[1] <= y < spin[3]):
                outside += 1
    check("转圈配色只出现在 Pic_RunGif 矩形内", outside == 0, f"{outside} 个像素溢出")

    # Lab_Run：794x34 @ (0,231)，taCenter。墨迹应完整落在框内且水平居中。
    run_label = cell(fields["Lab_Run"])
    box = bmp.ink_bbox(run_label)
    if check("Lab_Run 有文字墨迹", box is not None, str(run_label)):
        min_x, min_y, max_x, max_y, count = box
        center = (min_x + max_x) / 2.0
        expect_center = (run_label[0] + run_label[2]) / 2.0
        check("Lab_Run 文字没有截在框边", min_x >= run_label[0] + 1 and max_x <= run_label[2] - 2,
              f"ink={min_x}..{max_x} box={run_label[0]}..{run_label[2]}")
        check("Lab_Run 水平居中（±8px）", abs(center - expect_center) <= 8,
              f"ink_center={center} box_center={expect_center}")
        check("Lab_Run 墨迹在 DFM 矩形高度内", run_label[1] <= min_y and max_y < run_label[3],
              f"ink_y={min_y}..{max_y} box_y={run_label[1]}..{run_label[3]}")

    # Lab_Total：78x22 @ (13,331)，taRightJustify。墨迹右缘应贴近框右边。
    total_label = cell(fields["Lab_Total"])
    box = bmp.ink_bbox(total_label)
    if check("Lab_Total 有文字墨迹", box is not None, str(total_label)):
        min_x, min_y, max_x, max_y, count = box
        check("Lab_Total 墨迹在框内", min_x >= total_label[0] and max_x < total_label[2]
              and min_y >= total_label[1] and max_y < total_label[3],
              f"ink={box[:4]} box={total_label}")
        check("Lab_Total 右对齐（右缘距框右边 <= 10px）", total_label[2] - 1 - max_x <= 10,
              f"max_x={max_x} box_right={total_label[2]}")

    # Pro_Task（5px 细条）/ Pro_Total（10px）：底色应填在各自 DFM 矩形里，不越行。
    for name in ("Pro_Task", "Pro_Total"):
        rect = cell(fields[name])
        bars = bmp.count_color(rect, BAR_BG)
        width = rect[2] - rect[0]
        check(f"{name} 进度条底色画出来了（>= 2 行宽）", bars >= width * 2,
              f"{bars} px, rect={rect}")
        above = bmp.count_color((rect[0], rect[1] - 2, rect[2], rect[1]), BAR_BG)
        below = bmp.count_color((rect[0], rect[3], rect[2], rect[3] + 2), BAR_BG)
        check(f"{name} 进度条没有画到矩形外", above == 0 and below == 0,
              f"above={above} below={below}")


def check_done_page(bmp: Bmp, fields: dict[str, dict]) -> None:
    section("完成页（page-6）: 三个按钮 + 默认隐藏的成功/失败图与文案")
    check("完成页截图 800x540", (bmp.width, bmp.height) == (800, 540), f"{bmp.width}x{bmp.height}")

    # 成功图 / 失败图占同一矩形（331,96 118x96），默认都隐藏 → 矩形内应纯白。
    pic_rect = cell(fields["PIC_Success"])
    nonwhite = sum(
        1 for y in range(pic_rect[1], pic_rect[3]) for x in range(pic_rect[0], pic_rect[2])
        if bmp.pixel(x, y) != WHITE
    )
    check("PIC_Success / PIC_Error 默认隐藏（矩形内纯白）", nonwhite == 0, f"{nonwhite} px")

    # 成功文案 / 失败文案同矩形 (13,209) 762x19，默认都隐藏 → 纯白。
    text_rect = cell(fields["Lab_Complete"])
    nonwhite = sum(
        1 for y in range(text_rect[1], text_rect[3]) for x in range(text_rect[0], text_rect[2])
        if bmp.pixel(x, y) != WHITE
    )
    check("Lab_Complete / Lab_CompleteErr 默认隐藏（矩形内纯白）", nonwhite == 0, f"{nonwhite} px")

    # 三个按钮：关机 / 重启按 DFM，返回占图纸 Btn_Bugs 的矩形（331,268 118x27）。
    buttons = {
        "Btn_Shutdown": fields["Btn_Shutdown"],
        "Btn_Restart": fields["Btn_Restart"],
        "Btn_Back": fields["Btn_Bugs"],
    }
    for name, row in buttons.items():
        rect = cell(row)
        ink = [
            (x, y)
            for y in range(rect[1], rect[3])
            for x in range(rect[0], rect[2])
            if bmp.pixel(x, y) == BUTTON_TEXT
        ]
        if not check(f"{name} 文案画在 DFM 矩形内（文字色像素 >= 80）", len(ink) >= 80,
                     f"{len(ink)} px, rect={rect}"):
            continue
        xs = [p[0] for p in ink]
        ys = [p[1] for p in ink]
        center = (min(xs) + max(xs)) / 2.0
        expect_center = (rect[0] + rect[2]) / 2.0
        check(f"{name} 文案水平居中（±6px）", abs(center - expect_center) <= 6,
              f"ink_center={center} rect_center={expect_center}")
        check(f"{name} 文案完整落在按钮矩形内", rect[0] <= min(xs) and max(xs) < rect[2]
              and rect[1] <= min(ys) and max(ys) < rect[3],
              f"ink x={min(xs)}..{max(xs)} y={min(ys)}..{max(ys)} rect={rect}")
        # 按钮有浅色填充/描边：矩形内应同时出现非白底色，否则只是浮在白底上的字
        nonwhite = sum(
            1 for y in range(rect[1], rect[3]) for x in range(rect[0], rect[2])
            if bmp.pixel(x, y) != WHITE
        )
        check(f"{name} 按钮框画出来了（矩形内非白像素 >= 500）", nonwhite >= 500, f"{nonwhite} px")

    # 倒计时文案：DFM 矩形 (152,268) 288x12 → (152,375)-(440,387)。默认模型里可见，
    # 右侧被 Btn_Back 的同矩形覆盖（DFM 本来就把两者叠着）→ 只验左侧露出段。
    countdown = cell(fields["Lab_Countdown"])
    back_rect = cell(fields["Btn_Bugs"])
    shutdown_rect = cell(fields["Btn_Shutdown"])
    # 避开两枚按钮（返回占 Btn_Bugs 矩形、关机压在下半行）的边线与阴影，只取纯文字段
    visible = (countdown[0] - 2, countdown[1] - 2,
               min(countdown[2], back_rect[0], shutdown_rect[0] - 3), countdown[3] + 2)
    box = bmp.ink_bbox(visible)
    if check("Lab_Countdown 左侧露出段有文字墨迹", box is not None, str(visible)):
        min_x, min_y, max_x, max_y, count = box
        check("Lab_Countdown 从 DFM 左缘开始画", abs(min_x - countdown[0]) <= 2,
              f"min_x={min_x} box_left={countdown[0]}")
        check("Lab_Countdown 墨迹落在 DFM 高度内", countdown[1] <= min_y and max_y < countdown[3],
              f"ink_y={min_y}..{max_y} box_y={countdown[1]}..{countdown[3]}")


def main(argv: list[str]) -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")  # type: ignore[union-attr]

    ospt = None
    shots_prefix = None
    i = 1
    while i < len(argv):
        if argv[i] == "--shots" and i + 1 < len(argv):
            shots_prefix = argv[i + 1]
            i += 2
        elif ospt is None:
            ospt = argv[i]
            i += 1
        else:
            _say(f"未知参数: {argv[i]}")
            return 2
    if ospt is None:
        ospt = _default_ospt()

    _say(f"verify_ui_pixels: ospt={ospt} shots={shots_prefix or '(运行时生成)'}")

    section("前置")
    if shots_prefix is None and not check("ospt.exe 存在", os.path.isfile(ospt), ospt):
        return 1
    if not check("DFM 布局文件存在", os.path.isfile(LAYOUT), LAYOUT):
        return 1
    with open(LAYOUT, "r", encoding="utf-8") as handle:
        root = json.load(handle)

    if shots_prefix is None:
        shots_prefix, _ = capture(ospt)
    run_path = f"{shots_prefix}-5.bmp"
    done_path = f"{shots_prefix}-6.bmp"
    if not check("运行页截图存在", os.path.isfile(run_path), run_path):
        return 1
    if not check("完成页截图存在", os.path.isfile(done_path), done_path):
        return 1

    run_bmp = Bmp(run_path)
    done_bmp = Bmp(done_path)

    # 截图函数先铺洋红再让控件自己画：残留洋红 = 有地方没画到。
    for name, bmp in (("运行页", run_bmp), ("完成页", done_bmp)):
        magenta = sum(
            1 for y in range(bmp.height) for x in range(bmp.width) if bmp.pixel(x, y) == (255, 0, 255)
        )
        check(f"{name} 没有漏画的探测洋红像素", magenta == 0, f"{magenta} px")

    check_run_page(run_bmp, dfm_fields(root, "MlSkinTabSheet6"))
    check_done_page(done_bmp, dfm_fields(root, "MlSkinTabSheet7"))

    _say("")
    if _failures:
        _say(f"RESULT: FAILED  ({len(_failures)}/{_checks} checks failed)")
        for name in _failures:
            _say(f"  - {name}")
        return 1
    _say(f"RESULT: ALL PASSED  ({_checks} checks)")
    return 0


if __name__ == "__main__":
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")  # type: ignore[union-attr]
    sys.exit(main(sys.argv))
