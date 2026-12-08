#!/usr/bin/env python3
"""sc_frame_measure.py —— 把一张 SC 部署画面截帧量成一份可供复刻的规格（spec JSON）

为什么要有它：模块 1 那次是靠人肉数像素（读裁剪图、量墨迹边界）拿的参数，
四个模块各来一遍既慢又会漂。这里把「看图」变成可重复的算法。

    输入  一张部署阶段的全屏截图（BMP/PNG，任意分辨率）
    输出  归一化规格：进度条的上下沿/厚度/两端颜色、每个文字块的墨迹框、
          块内再切成「大数字 / 标题 / 副标题」、当前段的高亮色与下划线、
          中央状态字框、右上计时框、底色样本

所有几何值同时给「像素」和「相对屏宽/屏高的万分比」，换分辨率不变形。

用法：
    python tools/sc_frame_measure.py <frame.png> [--json out.json]

设计原则：只量「看得见的墨」，不猜语义。段数由墨迹聚类数量决定（不预设四段），
哪一段是当前段由颜色判（高亮色 ≠ 常规色）；模块 2/3/4 画法不同也能量。
"""
from __future__ import annotations

import json
import sys

try:
    from PIL import Image  # 只有读 PNG 时才用；BMP 走标准库，CI 不需要 Pillow
except ImportError:  # pragma: no cover
    Image = None


class _BmpPixels:
    """最小化的 BMP 像素访问器（只要 [x, y] → (r, g, b)）。

    为什么不直接用 Pillow：CI runner 没有装 Pillow，而**我们自己渲染出来的就是 BMP**。
    为了不让「装个依赖」成为流水线的前置条件，BMP 这条走纯标准库；
    PNG 才退回 Pillow（只有人工量真机帧时才用得上）。
    """

    def __init__(self, data, offset, width, height, stride, bpp):
        self._data = data
        self._offset = offset
        self._width = width
        self._height = height
        self._stride = stride
        self._step = max(1, bpp // 8)
        # BMP 的高度为正 = 自下而上存（绝大多数）；为负 = 自上而下
        self._top_down = height < 0
        self._height = abs(height)

    def __getitem__(self, key):
        x, y = key
        if x < 0 or y < 0 or x >= self._width or y >= self._height:
            return (0, 0, 0)
        row = y if self._top_down else self._height - 1 - y
        p = self._offset + row * self._stride + x * self._step
        data = self._data
        return (data[p + 2], data[p + 1], data[p])


class _BmpImage:
    def __init__(self, data, offset, width, height, stride, bpp):
        self.width = width
        self.height = abs(height)
        self._pixels = _BmpPixels(data, offset, width, height, stride, bpp)

    def load(self):
        return self._pixels


def load(path):
    """读一张图。BMP 走标准库（CI 用），PNG 走 Pillow（人工取证用）。"""
    with open(path, "rb") as handle:
        head = handle.read(2)
    if head == b"BM":
        with open(path, "rb") as handle:
            data = handle.read()
        offset = int.from_bytes(data[10:14], "little")
        width = int.from_bytes(data[18:22], "little", signed=True)
        height = int.from_bytes(data[22:26], "little", signed=True)
        bpp = int.from_bytes(data[28:30], "little")
        stride = ((abs(width) * bpp + 31) // 32) * 4
        image = _BmpImage(data, offset, width, height, stride, bpp)
        return image, image.load(), image.width, image.height

    if Image is None:
        raise RuntimeError("读 PNG 需要 Pillow（pip install pillow）；BMP 不需要")
    image = Image.open(path).convert("RGB")
    return image, image.load(), image.width, image.height


def is_ink(c, threshold=90):
    """背景是亮蓝渐变（中心 RGB(11,163,249)、边角 RGB(1,28,55)），三种背景色的红通道
    都在 1..15 —— 所以「红通道 ≥ 90」就是干净的「这里有字」判据：
    白字、橙字都满足；纯背景和进度条填充色（红 18）都不满足。"""
    return c[0] >= threshold


def is_hot(c):
    """SC 的高亮色 $002660EC = RGB(236,96,38)。"""
    return c[0] > 120 and c[1] < 190 and c[2] < 170 and c[0] - c[2] > 40


def longest_run(pixels, width, y, predicate):
    best = (0, 0, 0)
    start = None
    for x in range(width):
        if predicate(pixels[x, y]):
            if start is None:
                start = x
        else:
            if start is not None:
                if x - start > best[0]:
                    best = (x - start, start, x - 1)
                start = None
    if start is not None and width - start > best[0]:
        best = (width - start, start, width - 1)
    return best


def find_bar(pixels, width, height):
    """进度条 = 下半屏里「一整段连续同色、长度接近屏宽」的那几行。

    SC 的条满宽、无圆角、无分格：填充段与轨道段各自纯色，所以按「单色最长连续段」找，
    不依赖固定 y —— 换分辨率、换模块都能找到。

    两条排除条件（不加会把「没铺底的空屏」认成一条巨厚的条）：
      · 单色段的颜色不能等于页面底色（模块不透底时下半屏整片同色）；
      · 条带的高度不能超过屏高 12%（进度条不是一个大色块）。
    """
    background = pixels[2, 2]

    def far_from_background(c):
        return any(abs(c[i] - background[i]) > 20 for i in range(3))

    candidates = []
    for y in range(int(height * 0.5), height):
        best = (0, 0, 0, None)
        for probe in (0, width - 1, width // 2):
            ref = pixels[probe, y]

            def same(c, ref=ref):
                return all(abs(c[i] - ref[i]) <= 6 for i in range(3))

            run = longest_run(pixels, width, y, same)
            if run[0] > best[0]:
                best = (run[0], run[1], run[2], ref)
        # 单色段要够长（≥ 40% 屏宽），且颜色不能就是页面底色
        if best[0] >= width * 0.40 and far_from_background(best[3]):
            candidates.append((y, best))

    if not candidates:
        return None
    groups = []
    current = [candidates[0]]
    for item in candidates[1:]:
        if item[0] - current[-1][0] <= 1:
            current.append(item)
        else:
            groups.append(current)
            current = [item]
    groups.append(current)
    band = max(groups, key=len)
    if len(band) > height * 0.12:
        return None
    return [(y, item[1]) for y, item in band]


def measure_bar(pixels, width, height, band):
    top = band[0][0]
    bottom = band[-1][0]
    mid = (top + bottom) // 2
    left_color = pixels[0, mid]
    right_color = pixels[width - 1, mid]
    fill_end = -1
    for x in range(width - 1, -1, -1):
        c = pixels[x, mid]
        if any(abs(c[i] - right_color[i]) > 12 for i in range(3)):
            fill_end = x
            break
    return {
        "top": top,
        "bottom": bottom,
        "height": bottom - top + 1,
        "topPer10000": round(top * 10000 / height),
        "heightPer10000": round((bottom - top + 1) * 10000 / height),
        "fillColor": list(left_color),
        "trackColor": list(right_color),
        "fillEnd": fill_end,
        "fillPercent": round((fill_end + 1) * 10000 / width) / 100 if fill_end >= 0 else 0.0,
        # 直角还是圆角：圆角会让「左角」偏离填充色、「右角」偏离轨道色
        "squareCorners": all(
            all(abs(pixels[px, py][i] - (left_color if px == 0 else right_color)[i]) <= 12 for i in range(3))
            for px, py in ((0, top), (width - 1, top), (0, bottom), (width - 1, bottom))
        ),
    }


def find_underline(pixels, width, height, bar):
    """当前段下面的短横线：贴着屏底、颜色是高亮色、宽度远小于整屏。"""
    start_y = max(bar["bottom"] + 1, int(height * 0.95))
    best = None
    for y in range(start_y, height):
        run = (0, 0, 0)
        x = 0
        while x < width:
            if is_hot(pixels[x, y]):
                s = x
                while x < width and is_hot(pixels[x, y]):
                    x += 1
                if x - s > run[0]:
                    run = (x - s, s, x - 1)
            else:
                x += 1
        if run[0] and run[0] < width * 0.5:
            if best is None or run[0] > best[1][0]:
                best = (y, run, pixels[(run[1] + run[2]) // 2, y])
    if best is None:
        return None
    y, run, color = best
    probe_x = (run[1] + run[2]) // 2
    # 上下都数：best 取的是「最宽的那一行」，未必是线的第一行或最后一行
    top_row = y
    while top_row - 1 >= 0 and is_hot(pixels[probe_x, top_row - 1]):
        top_row -= 1
    bottom_row = y
    while bottom_row + 1 < height and is_hot(pixels[probe_x, bottom_row + 1]):
        bottom_row += 1
    thickness = bottom_row - top_row + 1
    return {
        "top": top_row,
        "bottom": bottom_row,
        "height": thickness,
        "left": run[1],
        "right": run[2],
        "width": run[0],
        "color": list(color),
        "topPer10000": round(top_row * 10000 / height),
        "widthPer10000": round(run[0] * 10000 / width),
        "leftPer10000": round(run[1] * 10000 / width),
    }


def cluster_columns(pixels, width, top, bottom, gap=28):
    """把 y 带里的墨迹按 x 空隙切成若干块 —— 一块就是一个「文字块」。"""
    columns = {}
    for y in range(top, bottom):
        for x in range(width):
            if is_ink(pixels[x, y]):
                entry = columns.setdefault(x, [y, y, 0, 0])
                entry[0] = min(entry[0], y)
                entry[1] = max(entry[1], y)
                if is_hot(pixels[x, y]):
                    entry[3] += 1
                else:
                    entry[2] += 1
    xs = sorted(columns)
    if not xs:
        return []
    blocks = []
    current = [xs[0]]
    for a, b in zip(xs, xs[1:]):
        if b - a <= gap:
            current.append(b)
        else:
            blocks.append(current)
            current = [b]
    blocks.append(current)

    out = []
    for block in blocks:
        x0, x1 = block[0], block[-1]
        y0 = min(columns[x][0] for x in block)
        y1 = max(columns[x][1] for x in block)
        out.append(
            {
                "left": x0,
                "right": x1,
                "top": y0,
                "bottom": y1,
                "width": x1 - x0 + 1,
                "height": y1 - y0 + 1,
                "leftPer10000": round(x0 * 10000 / width),
                "widthPer10000": round((x1 - x0 + 1) * 10000 / width),
                "hotInk": sum(columns[x][3] for x in block),
                "whiteInk": sum(columns[x][2] for x in block),
            }
        )
    for block in out:
        block["looksHot"] = block["hotInk"] > block["whiteInk"]
    return out


def split_digit_and_text(pixels, block, width):
    """块内再按 x 空隙切开：左边是「大数字」，右边是「标题 / 副标题」两行。

    SC 的段是「1  开始信息 / 收集信息与初始化安装」—— 数字与文字之间有一段空隙，
    而数字在 y 上和副标题重叠，所以光按行切分不开，必须先按列切。
    """
    x0, x1 = block["left"], block["right"]
    best_gap = (0, 0, 0)
    run_start = None
    for x in range(x0, x1 + 2):
        n = 0
        if x <= x1:
            n = sum(1 for y in range(block["top"], block["bottom"] + 1) if is_ink(pixels[x, y]))
        if n == 0:
            if run_start is None:
                run_start = x
        else:
            if run_start is not None:
                if x - run_start > best_gap[0]:
                    best_gap = (x - run_start, run_start, x - 1)
                run_start = None
    if run_start is not None and (x1 + 1) - run_start > best_gap[0]:
        best_gap = ((x1 + 1) - run_start, run_start, x1 + 1)

    parts = []
    if best_gap[0] >= 4:
        for left, right in ((x0, best_gap[1] - 1), (best_gap[2] + 1, x1)):
            if right < left:
                continue
            ys = [
                y
                for y in range(block["top"], block["bottom"] + 1)
                if any(is_ink(pixels[x, y]) for x in range(left, right + 1))
            ]
            if not ys:
                continue
            parts.append(
                {
                    "left": left,
                    "right": right,
                    "top": min(ys),
                    "bottom": max(ys),
                    "width": right - left + 1,
                    "height": max(ys) - min(ys) + 1,
                    "leftPer10000": round(left * 10000 / width),
                }
            )
    else:
        parts = [dict(block)]

    # 右边那部分再按行切开：标题一行、副标题一行
    if len(parts) == 2:
        text = parts[1]
        rows = {}
        for y in range(text["top"], text["bottom"] + 1):
            n = sum(1 for x in range(text["left"], text["right"] + 1) if is_ink(pixels[x, y]))
            if n:
                rows[y] = n
        ys = sorted(rows)
        lines = []
        if ys:
            current = [ys[0]]
            for a, b in zip(ys, ys[1:]):
                if b - a <= 4:
                    current.append(b)
                else:
                    lines.append({"top": current[0], "bottom": current[-1]})
                    current = [b]
            lines.append({"top": current[0], "bottom": current[-1]})
            for line in lines:
                line["height"] = line["bottom"] - line["top"] + 1
        text["lines"] = lines
    return parts


def measure_center_text(pixels, width, height, bar):
    """进度条上方那一行状态字（SC 是「准备就绪」）。只扫中间 15%..85%，
    把右上角计时排除在外。"""
    x0, x1 = int(width * 0.15), int(width * 0.85)
    top, bottom = int(height * 0.60), bar["top"] - 1
    pts = [(x, y) for y in range(top, bottom) for x in range(x0, x1) if is_ink(pixels[x, y])]
    if not pts:
        return None
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return {
        "left": min(xs),
        "right": max(xs),
        "top": min(ys),
        "bottom": max(ys),
        "height": max(ys) - min(ys) + 1,
        "centered": abs((min(xs) + max(xs)) / 2 - width / 2) < width * 0.03,
        "topPer10000": round(min(ys) * 10000 / height),
        "heightPer10000": round((max(ys) - min(ys) + 1) * 10000 / height),
    }


def measure_timer(pixels, width, height, bar):
    """右上角计时：条上方、右侧 12% 宽度里的墨迹。"""
    x_from = int(width * 0.88)
    y_from = max(0, int(height * 0.70))
    y_to = bar["top"] - 1
    pts = [(x, y) for y in range(y_from, y_to) for x in range(x_from, width) if is_ink(pixels[x, y])]
    if not pts:
        return None
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return {
        "left": min(xs),
        "right": max(xs),
        "top": min(ys),
        "bottom": max(ys),
        "height": max(ys) - min(ys) + 1,
        "rightMargin": width - 1 - max(xs),
        "topPer10000": round(min(ys) * 10000 / height),
        "heightPer10000": round((max(ys) - min(ys) + 1) * 10000 / height),
    }


def measure_background(pixels, width, height):
    def sample(x, y):
        return list(pixels[x, y])

    center = sample(width // 2, height // 2)
    corner = sample(2, 2)
    return {
        "center": center,
        "topLeft": corner,
        "topRight": sample(width - 3, 2),
        "bottomLeft": sample(2, height - 3),
        "bottomRight": sample(width - 3, height - 3),
        "isGradient": center != corner,
    }


def is_vivid(c):
    """多彩条的填充色：高饱和 + 亮 + 蓝通道不是最大的那个。
    只判「饱和 + 亮」会把背景也算进来 —— 背景中心 RGB(11,163,249) 的 max-min 也有 238；
    但背景与条的区别很干脆：背景是蓝通道占优，条的填充是红或绿占优，
    轨道灰 (93,93,93) 与白字 (255,255,255) 则饱和度为 0。"""
    return max(c) - min(c) >= 110 and max(c) >= 170 and c[2] < max(c)


def find_color_bar(pixels, width, height):
    """多彩进度条（模块 3）：一条横贯屏幕的细带，填充是横向渐变。
    先用「高饱和像素占半屏以上」找填充行，再把上下各 1px 的单色描边并进来。"""
    rows = []
    step_x = 4
    # 阈值取「8% 屏宽」，不是 20%：验收渲染时进度可能只有 10%，
    # 已填段只占 10% 就找不到条了（实测踩过）。渐变背景被 is_vivid 的
    # 「蓝通道不能最大」挡在外面，所以阈值低到这个程度也不会误判。
    need = max(8, (width // step_x) * 8 // 100)
    for y in range(height):
        hits = sum(1 for x in range(0, width, step_x) if is_vivid(pixels[x, y]))
        if hits >= need:
            rows.append(y)
    if not rows:
        return None
    top, bottom = rows[0], rows[-1]
    # 描边：紧邻的上一行 / 下一行若整行是同一个非背景色，算条的边框
    def uniform_row(y):
        first = pixels[2, y]
        for x in range(2, width, 6):
            if pixels[x, y] != first:
                return None
        return first

    # 描边只有 1px，而且是「整行近灰」。上下各查一次，能并进来就并 ——
    # 不要求上下都有：页面上沿若是渐变背景，上面那行本来就不是单色。
    border = []
    for direction in (-1, 1):
        y = top - 1 if direction < 0 else bottom + 1
        while 0 <= y < height:
            c = uniform_row(y)
            if c is None or max(c) - min(c) > 20 or max(c) < 40:
                break
            if not border:
                border = list(c)
            if direction < 0:
                top = y
            else:
                bottom = y
            y += direction
    return {"top": top, "bottom": bottom, "borderColor": border}


def measure_color_bar(pixels, width, height, band):
    top, bottom = band["top"], band["bottom"]
    # 采样行取「顶部描边下面第 2 行」，不是条中线：条的下半截是压暗装饰
    # （见 module_color_bar 的竖向剖面），中线在小尺寸下会落在压暗区，
    # 量出来的颜色比源色暗一档（CI 的 1024×768 就踩过：194 vs 254）。
    mid = min(bottom - 1, top + 2)
    # 轨道色：右端 1px 是描边（比轨道深一档），不能拿它当轨道。
    # 判据改成「从这里往右连续 12 个像素同色」——轨道是一整段纯色，渐变段不可能满足。
    track = None
    filled = width
    for x in range(width - 14, 1, -1):
        c = pixels[x, mid]
        if all(pixels[x + k, mid] == c for k in range(0, 12)):
            track = list(c)
            left = x
            while left > 1 and pixels[left, mid] == c:
                left -= 1
            filled = left + 1
            break

    # 渐变样本：t = x / filled，与填充百分比无关地铺满整段（实测四个不同进度的帧
    # 色序完全一致，说明 SC 是把整条彩虹压进已填部分，而不是只露出前面一截）
    stops = []
    count = 16
    for i in range(count + 1):
        t = i / count
        x = min(max(1, int(t * (filled - 1))), filled - 1) if filled > 1 else 1
        stops.append({"t": round(t, 4), "rgb": list(pixels[x, mid])})

    # 竖向剖面：条内部是「顶部一行提亮 + 中间本色 + 下半渐暗」的立体感
    profile = []
    for y in range(top, bottom + 1):
        profile.append(list(pixels[filled // 2 if filled > 2 else 1, y]))

    return {
        "top": top,
        "bottom": bottom,
        "height": bottom - top + 1,
        "topPer10000": round(top * 10000 / height),
        "heightPer10000": round((bottom - top + 1) * 10000 / height),
        "left": 0,
        "right": width - 1,
        "fullWidth": True,
        "squareCorners": True,
        "borderColor": band["borderColor"],
        "trackColor": list(track),
        "fillEnd": filled,
        "fillPercent": round(filled * 100.0 / width, 2),
        "ramp": stops,
        "rampSpansFilled": True,
        "verticalProfile": profile,
    }


def measure_right_lines(pixels, width, height, bar):
    """条下方的右对齐文字行（模块 3 是「F1/F2/F3 快捷键提示」+「系统时间/已用时间」两行）。"""
    lines = []
    rows = []
    for y in range(bar["bottom"] + 1, height):
        if any(is_ink(pixels[x, y], 200) for x in range(0, width, 2)):
            rows.append(y)
    if not rows:
        return lines
    groups = []
    current = [rows[0]]
    for value in rows[1:]:
        if value - current[-1] <= 6:
            current.append(value)
        else:
            groups.append((current[0], current[-1]))
            current = [value]
    groups.append((current[0], current[-1]))
    for top, bottom in groups:
        xs = [x for x in range(width) if any(is_ink(pixels[x, y], 200) for y in range(top, bottom + 1))]
        if not xs:
            continue
        lines.append({
            "top": top,
            "bottom": bottom,
            "inkHeight": bottom - top + 1,
            "left": min(xs),
            "right": max(xs),
            "width": max(xs) - min(xs) + 1,
            "topPer10000": round(top * 10000 / height),
            "rightMarginPer10000": round((width - 1 - max(xs)) * 10000 / width),
        })
    return lines


def build_bar_spec(path):
    """多彩进度条模块（模块 3）的规格。与 build_spec 分开是因为版面结构完全不同：
    没有分格文字块、没有下划线，条本身是横向渐变。"""
    image, pixels, width, height = load(path)
    band = find_color_bar(pixels, width, height)
    if band is None:
        return None, "找不到多彩进度条（没有高饱和的横贯细带）"
    bar = measure_color_bar(pixels, width, height, band)
    return {
        "source": path.replace("\\", "/"),
        "width": width,
        "height": height,
        "bar": bar,
        "rightLines": measure_right_lines(pixels, width, height, bar),
        "centerText": measure_center_text(pixels, width, height, bar),
        "background": measure_background(pixels, width, height),
    }, None


def build_spec(path):
    image, pixels, width, height = load(path)
    band = find_bar(pixels, width, height)
    if band is None:
        return None, "找不到进度条（下半屏没有满宽同色带）"

    bar = measure_bar(pixels, width, height, band)
    underline = find_underline(pixels, width, height, bar)
    # 文字块只在「条下面、下划线上面」这段里找：条的下沿有 1px 过渡色、
    # 下划线本身是一条横贯的线，两者都会把几段并成一块。
    stage_top = bar["bottom"] + 4
    stage_bottom = underline["top"] - 1 if underline else height
    stages = cluster_columns(pixels, width, stage_top, stage_bottom)
    for stage in stages:
        stage["parts"] = split_digit_and_text(pixels, stage, width)

    return {
        "source": path.replace("\\", "/"),
        "width": width,
        "height": height,
        "bar": bar,
        "stages": stages,
        "stageCount": len(stages),
        "hotStageIndex": next((i for i, s in enumerate(stages) if s["looksHot"]), None),
        "underline": underline,
        "centerText": measure_center_text(pixels, width, height, bar),
        "timer": measure_timer(pixels, width, height, bar),
        "background": measure_background(pixels, width, height),
    }, None


def describe(spec, out_path):
    if out_path:
        print(f"规格已写入: {out_path}")
    print(f"画面 {spec['width']}x{spec['height']}")
    bar = spec["bar"]
    print(
        "进度条 顶 {top}({topPer10000}/10000) 高 {height}({heightPer10000}/10000) "
        "填充 {fillColor} 轨道 {trackColor} 已填 {fillPercent}% 直角={squareCorners}".format(**bar)
    )
    print(f"文字块 {spec['stageCount']} 块，当前段 = {spec['hotStageIndex']}")
    for i, stage in enumerate(spec["stages"]):
        print(
            f"  #{i + 1} 左 {stage['left']}({stage['leftPer10000']}/10000) "
            f"宽 {stage['width']}({stage['widthPer10000']}/10000) 高 {stage['height']} "
            f"高亮={stage['looksHot']}"
        )
        for j, part in enumerate(stage["parts"]):
            role = "数字" if j == 0 else "文字"
            print(
                f"      {role} 左 {part['left']} 宽 {part['width']} "
                f"y {part['top']}..{part['bottom']} 字高 {part['height']}"
            )
            for line in part.get("lines", []):
                print(f"          行 y {line['top']}..{line['bottom']} 字高 {line['height']}")
    if spec["underline"]:
        u = spec["underline"]
        print(
            f"下划线 顶 {u['top']}({u['topPer10000']}/10000) 高 {u['height']} "
            f"宽 {u['width']}({u['widthPer10000']}/10000) 色 {u['color']}"
        )
    else:
        print("下划线 无")
    if spec["centerText"]:
        c = spec["centerText"]
        print(f"中央字 字高 {c['height']} 居中={c['centered']} 顶 {c['topPer10000']}/10000")
    if spec["timer"]:
        t = spec["timer"]
        print(f"计时 字高 {t['height']} 右边距 {t['rightMargin']} 顶 {t['topPer10000']}/10000")
    print("底色 中心 {center} 左上 {topLeft} 渐变={isGradient}".format(**spec["background"]))


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    path = argv[0]
    out_path = argv[argv.index("--json") + 1] if "--json" in argv else None
    spec, error = build_spec(path)
    if spec is None:
        print(error)
        return 1
    text = json.dumps(spec, ensure_ascii=False, indent=2)
    if out_path:
        with open(out_path, "w", encoding="utf-8") as handle:
            handle.write(text)
    describe(spec, out_path)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
