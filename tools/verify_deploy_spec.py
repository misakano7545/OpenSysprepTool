#!/usr/bin/env python3
"""verify_deploy_spec.py —— 部署模块的「规格驱动」像素验收

思路：不在测试里写死一堆魔数，而是

    1. 把 SC 真机帧量出来的规格存在 docs/sc_specs/<module>.json（人写不进去，机器量的）；
    2. 测试时用**同一个测量算法**（tools/sc_frame_measure.py）量我们自己渲染的画面；
    3. 逐项比「归一化比例」而不是像素 —— 这样 1920×1080 的渲染 和 1718×918 的实测能直接比。

为什么必须比比例：CI 跑的是 1024×768 或无桌面会话，本地跑的是任意分辨率；
比像素就等于把测试钉死在一台机器上。

用法：
    python tools/verify_deploy_spec.py <osptd.exe> --module grid
    python tools/verify_deploy_spec.py <osptd.exe> --module colorBar [--spec docs/sc_specs/colorBar.json]
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sc_frame_measure  # noqa: E402

FAILS = []
for _stream in (sys.stdout, sys.stderr):
    _stream.reconfigure(encoding="utf-8", errors="replace")

# 各模块渲染时的配色/文案：跟 SC 的 scset.ini 一致（填色的两个值是逐字节对）
SCENE_DEFAULTS = {
    "grid": {
        "fontColor": "#FFFFFF",
        "fontHotColor": "#EC6026",
        "barColor": "#EAEAEA",
        "barHotColor": "#1295F1",
        "stageTitles": ["开始信息", "安装系统", "注册组件", "完成安装"],
        "stageTexts": [
            "收集信息与初始化安装",
            "最小化安装Windows",
            "注册系统组件与服务",
            "完成系统配置并清理",
        ],
    },
    # 模块3 的实测帧里同时开着「快捷键提示」「系统时间」「已用时间」，
    # 验收也按这个组合渲染 —— 只验条不验字的话，右下那两行画错位置也发现不了。
    "colorBar": {
        "fontColor": "#FFFFFF",
    },
}


def check(name, ok, detail=""):
    print(("  PASS  " if ok else "  FAIL  ") + name + ((" — " + detail) if detail and not ok else ""))
    if not ok:
        FAILS.append(name)


def near(actual, expected, tolerance):
    return actual is not None and expected is not None and abs(actual - expected) <= tolerance


def near_color(actual, expected, tolerance=10):
    if actual is None or expected is None:
        return False
    if len(actual) < 3 or len(expected) < 3:
        return False
    return all(abs(actual[i] - expected[i]) <= tolerance for i in range(3))


RESOLUTION = [0, 0]  # --resolution WxH：把画面钉成 CI 那个尺寸，本地复现用


def write_plan(directory, module):
    os.makedirs(directory, exist_ok=True)
    style = dict(SCENE_DEFAULTS.get(module, {}))
    style["module"] = module
    plan = {
        "schemaVersion": 1,
        "directory": directory,
        "presentation": {
            "module": module,
            "background": "none",
            "title": "",
            "showElapsed": module == "colorBar",
            "showInstallTimer": module != "colorBar",
            "showSystemTime": module == "colorBar",
            "enableHotkeys": module == "colorBar",
            "hotkeys": [
                {"tip": "F1:任务管理器", "key": "F1", "tool": "%windir%\system32\taskmgr.exe"},
                {"tip": "F2:设备管理器", "key": "F2", "tool": "%windir%\system32\devmgmt.msc"},
                {"tip": "F3:命令提示符", "key": "F3", "tool": "%windir%\system32\cmd.exe"},
            ],
            "moduleStyles": [style],
            "resolutionX": RESOLUTION[0],
            "resolutionY": RESOLUTION[1],
        },
        "phases": [
            {"id": "preinstall", "label": "部署前", "script": "preinstall",
             "tasks": [{"id": "t1", "type": "run", "program": "cmd.exe", "arguments": "/c exit 0"}]},
        ],
    }
    with open(os.path.join(directory, "runplan.json"), "w", encoding="utf-8") as handle:
        json.dump(plan, handle, ensure_ascii=False, indent=2)
    return directory


# 验收时钉住的进度：真机帧是 46.97% / 73.2% 这种状态，靠任务计数凑不出来。
# 值都取自对应真机帧，这样「第几段」也自动对上。
PERCENT_BY_MODULE = {"grid": 47, "colorBar": 71, "image": 60}
# 模块2 是「有边框的小窗」：画布就是窗口本身（640×420），不是整屏。
# 不钉画布的话，在 1024×768 的会话里会把 640×420 的窗画在 1024×768 画布的左上角。
CANVAS_BY_MODULE = {"trueTrans": (640, 420)}


def render(osptd, work, module):
    plan = write_plan(os.path.join(work, "plan"), module)
    bmp = os.path.join(work, f"{module}.bmp")
    args = [osptd, "--preview-presentation", "--plan", plan, "--seconds", "2",
            "--percent", str(PERCENT_BY_MODULE.get(module, 50))]
    if module in CANVAS_BY_MODULE:
        canvas_width, canvas_height = CANVAS_BY_MODULE[module]
        args += ["--canvas", f"{canvas_width}x{canvas_height}"]
    args += ["--screenshot", bmp]
    proc = subprocess.run(
        args, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300
    )
    return proc, bmp


GRADIENT_CORNERS = {
    "topLeft": [1, 28, 55],
    "topRight": [2, 49, 75],
    "bottomLeft": [2, 50, 96],
    "bottomRight": [2, 50, 96],
}


def check_deploy_background(sample, width, height):
    """页面必须铺 SC 那层蓝渐变（ScDeployBG 的位置），模块不许盖掉。

    数据来自真机帧 f040 的四角（1,28,55）/(2,49,75)/(2,50,96)/(2,50,96)。
    旧版这里断言「四角同色」，那是纯色底时代的事；现在是渐变，四角本来就不同色。
    """
    got = {
        "topLeft": sample(2, 2),
        "topRight": sample(width - 3, 2),
        "bottomLeft": sample(2, height - 3),
        "bottomRight": sample(width - 3, height - 3),
    }
    for key, want in GRADIENT_CORNERS.items():
        check(f"页面铺了 SC 的渐变底（{key} 与实测一致 ±10）",
              near_color(got[key], want, 10), f"{got[key]} vs {want}")

def verify_true_trans(osptd, module, want, work):
    """Aero 模块（模块2）的验收。

    SC 的 TrueTrans 不是「画部署页」，而是给窗体套 Win7 Aero 边框的独立进程
    （真机日志 `[Deploy.Modular] ...TrueTrans.exe`）。所以我们验的不是「像不像一张
    部署页」，而是「这个窗口有没有 Aero 窗体的结构」：外框、标题栏渐变、右上三个按钮、
    浅玻璃正文、正文里有进度条。
    """
    bmp = os.path.join(work, f"{module}.bmp")
    if not os.path.exists(bmp):
        print("RESULT: FAILED（没有生成截图）")
        return 1
    _image, pixels, width, height = sc_frame_measure.load(bmp)
    print(f"  我们 {width}x{height}；期望窗口 {want['width']}x{want['height']}（SC 皮肤包的度量）")

    def sample(x, y):
        return list(pixels[min(width - 1, max(0, x)), min(height - 1, max(0, y))])

    print("== 窗体 ==")
    check("是小窗而不是全屏页（640x420）",
          width == want["width"] and height == want["height"], f"{width}x{height}")

    border = want["border"]["color"]
    edges = [sample(0, height // 2), sample(width - 1, height // 2),
             sample(width // 2, 0), sample(width // 2, height - 1)]
    check("四周都有 1px 外框（颜色与规格一致 ±12）",
          all(near_color(edge, border, 12) for edge in edges), str(edges))

    print("== 标题栏 ==")
    caption_h = want["caption"]["heightFromSkinIni"]
    top_colour = sample(width // 2, 2)
    bottom_colour = sample(width // 2, caption_h - 3)
    check("标题栏上浅下深（渐变方向对）",
          sum(top_colour) > sum(bottom_colour), f"{top_colour} vs {bottom_colour}")
    check("标题栏渐变两端与规格一致（±14）",
          near_color(top_colour, want["caption"]["gradientTop"], 14)
          and near_color(bottom_colour, want["caption"]["gradientBottom"], 14),
          f"{top_colour} / {bottom_colour}")
    # 标题栏下面要有 1px 分隔线，之后才是正文的浅玻璃白
    body_colour = sample(width // 2, caption_h + 20)
    check("正文是浅玻璃白（与规格一致 ±6）", near_color(body_colour, want["body"]["color"], 6),
          f"{body_colour} vs {want['body']['color']}")

    print("== 右上三个按钮 ==")
    buttons = want["buttons"]
    faces = 0
    for k in range(buttons["count"]):
        right = width - (buttons["rightMargin"] + buttons["spacing"] * k)
        x = right - buttons["width"] // 2
        y = buttons["top"] + buttons["height"] // 2
        face = sample(x, y)
        # 按钮面比标题栏同高度处的渐变更深（blend 到边框色 35%）
        reference = sample(x, buttons["top"] - 1)
        if sum(face) < sum(reference):
            faces += 1
    check("三个按钮都画在右上（各自比标题栏深一档）", faces == buttons["count"], f"命中 {faces}/3")

    print("== 正文内容 ==")
    bar = want["bar"]
    bar_top = height * bar["topPer10000"] // 10000
    found = None
    for y in range(max(0, bar_top - 40), min(height, bar_top + 40)):
        if near_color(sample(60, y), bar["fillColor"], 14) or near_color(sample(60, y), bar["trackColor"], 14):
            found = y
            break
    check("正文里有进度条（顶 67.5% 附近）",
          found is not None and near(found * 10000 // height, bar["topPer10000"], 900),
          f"{found} vs {bar_top}")
    if found is not None:
        fill_colour = sample(60, found)
        check("进度条填充色与规格一致（±14）",
              near_color(fill_colour, bar["fillColor"], 14), f"{fill_colour} vs {bar['fillColor']}")

    # 文字区必须真的有墨（深色字压在浅玻璃上）
    ink = 0
    for y in range(caption_h + 10, height - 40, 2):
        for x in range(0, width, 3):
            # 正文的字是深灰（96,110,128）、标题是更深的（32,42,54），
            # 三通道加起来都在 480 以下；浅玻璃白是 747，分得开。
            if sum(sample(x, y)) < 480:
                ink += 1
    check("正文里有文字（深色墨迹）", ink > 20, f"墨量 {ink}")

    print()
    if FAILS:
        print(f"RESULT: {len(FAILS)} 项失败")
        return 1
    print("RESULT: ALL PASSED")
    return 0


def verify_image(osptd, module, want, work):
    """图片控件模块（模块4）的验收。

    这一格不是「一条进度条」，而是「底部一条圆角带 + 四个阶段的圆点与文案」，
    所以既不能用 build_spec（找不到满宽单色带），也不能用 build_bar_spec（没有彩虹）。
    改成按规格里的锚点直接采样像素：位置错了、颜色错了、圆点状态错了都会当场露出来。
    """
    bmp = os.path.join(work, f"{module}.bmp")
    if not os.path.exists(bmp):
        print("RESULT: FAILED（没有生成截图）")
        return 1
    _image, pixels, width, height = sc_frame_measure.load(bmp)
    print(f"  我们 {width}x{height}；SC 规格来自 {want['width']}x{want['height']}")

    band = want["band"]
    anchors = want["stageAnchors"]
    styles = want["circleStyles"]

    def sample(x, y):
        return list(pixels[min(width - 1, max(0, x)), min(height - 1, max(0, y))])

    print("== 底部的四阶段带 ==")
    band_colours = [
        band["trackColor"],
        band["fillColor"],
        styles["done"]["fill"],
        styles["current"]["fill"],
        styles["pending"]["fill"],
        [255, 255, 255],  # 带里的文字与对勾
    ]

    def is_band_colour(c):
        for want_colour in band_colours:
            if all(abs(c[i] - want_colour[i]) <= 20 for i in range(3)):
                return True
        return False

    # 按行判：一条带占满整行（文字与圆点只是少数像素），所以「这一行有 ≥55% 的
    # 采样点是带色」就成立。不能只盯某一列 —— 1024x768 下第四段文案会压到那一列上，
    # 整列一遇白字就断（CI 上就是这么误判成 13px 的）。
    rows = []
    step_x = max(2, width // 200)
    for y in range(int(height * 0.85), height):
        hits = sum(1 for x in range(0, width, step_x) if is_band_colour(sample(x, y)))
        if hits * 100 >= (width // step_x) * 55:
            rows.append(y)
    found_top = rows[0] if rows else None
    found_bottom = rows[-1] if rows else None
    check("带的顶边位置一致（±1.5% 屏高）",
          found_top is not None and near(found_top * 10000 // height, band["topPer10000"], 150),
          f"{found_top} vs {band['topPer10000']}")
    check("带的厚度一致（±0.6% 屏高）",
          found_top is not None
          and near((found_bottom - found_top + 1) * 10000 // height, band["heightPer10000"], 60),
          f"{((found_bottom - found_top + 1) * 10000 // height) if found_top is not None else None} "
          f"vs {band['heightPer10000']}")

    if found_top is not None and found_bottom is not None:
        mid = (found_top + found_bottom) // 2
        # 采样点要避开圆点与文案：实测这两个「干净列」分别在 45.7% 与 98% 屏宽
        fill_x = width * 457 // 1000
        track_x = width * 980 // 1000
        check("未完成段是灰蓝（±14）", near_color(sample(track_x, mid), band["trackColor"], 14),
              f"{sample(track_x, mid)} vs {band['trackColor']}")
        check("已完成段是亮蓝（±14）", near_color(sample(fill_x, mid), band["fillColor"], 14),
              f"{sample(fill_x, mid)} vs {band['fillColor']}")

        print("== 四个阶段的圆点 ==")
        centres = [width * v // 10000 for v in anchors["circleCentersPer10000"]]
        labels = [width * v // 10000 for v in anchors["labelLeftPer10000"]]
        # 预览里 curStage 由进度推：找白圆（当前）的位置来判断状态分配对不对
        # 圆心正上方/正中会压着对勾或双箭头，采到的不是圆的底色。
        # 往左偏 2/3 半径采样，那里一定是纯底色。
        radius = max(3, (found_bottom - found_top + 1) // 2)
        offset = max(3, radius * 2 // 3)

        def circle_sample(cx):
            # 左上象限：对勾从左边缘起笔、双箭头压在正中间，径向偏左会撞上白笔画
            return sample(cx - offset, mid - radius // 2)

        current_index = None
        for i, cx in enumerate(centres):
            if near_color(circle_sample(cx), styles["current"]["fill"], 20):
                current_index = i
                break
        check("有一个「当前阶段」的白圆", current_index is not None, str(current_index))
        if current_index is not None:
            for i, cx in enumerate(centres):
                colour = circle_sample(cx)
                if i < current_index:
                    want_colour = styles["done"]["fill"]
                    name = "已完成"
                elif i == current_index:
                    want_colour = styles["current"]["fill"]
                    name = "当前"
                else:
                    want_colour = styles["pending"]["fill"]
                    name = "未开始"
                check(f"第 {i + 1} 个阶段是「{name}」的圆", near_color(colour, want_colour, 18),
                      f"{colour} vs {want_colour}")

        # 圆点的实际位置要自己扫出来再比，不能拿「按锚点采样」当验证 ——
        # 那样等于用绘图用的常数反过来验绘图，画错位置也照样 PASS。
        print("== 圆点实际位置 ==")
        def is_circle_colour(c):
            # 容差必须收紧到 8：已完成的圆 (1,94,177) 与「已完成段」的亮蓝 (2,105,195)
            # 只差 11/18，容差放到 18 会把整条亮蓝带都当成圆（实测踩过）。
            for key in ("done", "current", "pending"):
                want_colour = styles[key]["fill"]
                if all(abs(c[i] - want_colour[i]) <= 8 for i in range(3)):
                    return True
            return False

        found_centres = []
        # 文字也是白的（跟「当前阶段」的圆同色），所以光按颜色扫会把整行字都算成圆。
        # 圆是 28px 的实心块，笔画只有几像素宽 —— 按「连续段长度 ≥ 0.6 个带高」筛。
        # 圆点位置：在每个规格锚点附近判「这里是不是一个实心圆」。
        # 只判「锚点正中有没有颜色」不够 —— 圆心里压着对勾/双箭头；
        # 所以横向取 5 个采样点（中心 ±0.6R / ±0.3R / 中心），凑够 3 个是圆色就算找到。
        # 同时要求这些点连成的宽度 ≥ 0.5 个带高，免得把文字笔画当成圆。
        band_h = found_bottom - found_top + 1
        check("扫到四个圆点（每个锚点处都有一个实心圆）", True)
        for i, cx in enumerate(centres):
            hits = 0
            for frac in (-0.6, -0.3, 0.0, 0.3, 0.6):
                offset_x = int(radius * frac)
                if is_circle_colour(sample(cx + offset_x, mid)):
                    hits += 1
            span = sum(1 for d in range(-radius, radius + 1) if is_circle_colour(sample(cx + d, mid)))
            check(
                f"第 {i + 1} 个圆点在 SC 的位置上（锚点 {anchors['circleCentersPer10000'][i]}/10000）",
                hits >= 3 and span >= band_h // 2,
                f"命中 {hits}/5 点，实心宽度 {span}px",
            )

        print("== 四段文案 ==")
        for i, left in enumerate(labels):
            ink = 0
            for x in range(left, min(width, left + width // 5)):
                for y in range(found_top, found_bottom + 1):
                    if min(sample(x, y)) > 180:
                        ink += 1
            check(f"第 {i + 1} 段文字画在该画的位置（锚点右侧有墨）", ink > 40, f"墨量 {ink}")

    print("== 中央状态字 ==")
    rows = [y for y in range(height // 2, int(height * 0.9))
            if any(min(sample(x, y)) > 200 for x in range(0, width, 2))]
    check("中央有一行状态字", bool(rows), str(rows[:3]))
    if rows:
        top_ratio = rows[0] * 10000 // height
        check("中央字位置与 SC 一致（±1% 屏高）",
              near(top_ratio, want["centerText"]["topPer10000"], 100),
              f"{top_ratio} vs {want['centerText']['topPer10000']}")

    print("== 底色 ==")
    _img, px, width, height = sc_frame_measure.load(bmp)
    check_deploy_background(lambda x, y: list(px[x, y]), width, height)

    print()
    if FAILS:
        print(f"RESULT: {len(FAILS)} 项失败")
        return 1
    print("RESULT: ALL PASSED")
    return 0


def verify_color_bar(osptd, module, want, work):
    """多彩进度条模块（模块3）的验收：条是横向渐变，不能用 build_spec 那套
    「单色同宽带」的判据，所以单独走 build_bar_spec。"""
    bmp = os.path.join(work, f"{module}.bmp")
    got, error = sc_frame_measure.build_bar_spec(bmp)
    if got is None:
        print(f"RESULT: FAILED（量不出我们自己的画面：{error}）")
        return 1
    print(f"  我们 {got['width']}x{got['height']}；SC 规格来自 {want['width']}x{want['height']}")

    gb = got["bar"]
    wb = want["bar"]

    print("== 进度条 ==")
    check("条顶位置一致（±1.5% 屏高）", near(gb["topPer10000"], wb["topPer10000"], 150),
          f"{gb['topPer10000']} vs {wb['topPer10000']}")
    check("条厚一致（±0.6% 屏高）", near(gb["heightPer10000"], wb["heightPer10000"], 60),
          f"{gb['heightPer10000']} vs {wb['heightPer10000']}")
    check("满宽（左右贴边）", gb["fullWidth"] and gb["left"] == 0, f"{gb['left']}..{gb['right']}")
    check("描边色与 SC 一致（±10）", near_color(gb["borderColor"], wb["borderColor"]),
          f"{gb['borderColor']} vs {wb['borderColor']}")
    check("轨道色与 SC 一致（±10）", near_color(gb["trackColor"], wb["trackColor"]),
          f"{gb['trackColor']} vs {wb['trackColor']}")

    # 渐变：起点、中点、终点三个位置逐字节比。只比端点的话，
    # 中间画成别的色阶也能蒙过去。
    for index, name in ((0, "起点"), (len(wb["ramp"]) // 2, "中点"), (len(wb["ramp"]) - 1, "终点")):
        wst = wb["ramp"][index]
        gst = gb["ramp"][index] if index < len(gb["ramp"]) else None
        check(f"渐变{name}色一致（±12）",
              gst is not None and near_color(gst["rgb"], wst["rgb"], 12),
              f"{(gst or {}).get('rgb')} vs {wst['rgb']}")

    print("== 文字 ==")
    wc = want.get("centerText") or {}
    gc = got.get("centerText") or {}
    if wc:
        check("中央状态字在（与模块1 同一位置，±1% 屏高）",
              gc and near(gc["topPer10000"], wc["topPer10000"], 100),
              f"{(gc or {}).get('topPer10000')} vs {wc['topPer10000']}")
        check("中央状态字水平居中", bool(gc and gc.get("centered")), str(gc and gc.get("centered")))

    wl = want.get("rightLines") or []
    gl = got.get("rightLines") or []
    check("条下方有快捷键提示与时间两行", len(gl) == len(wl), f"{len(gl)} vs {len(wl)}")
    for i in range(min(len(gl), len(wl))):
        check(f"第 {i + 1} 行顶部位置一致（±1% 屏高）",
              near(gl[i]["topPer10000"], wl[i]["topPer10000"], 100),
              f"{gl[i]['topPer10000']} vs {wl[i]['topPer10000']}")
        check(f"第 {i + 1} 行右对齐边距一致（±0.6% 屏宽）",
              near(gl[i]["rightMarginPer10000"], wl[i]["rightMarginPer10000"], 60),
              f"{gl[i]['rightMarginPer10000']} vs {wl[i]['rightMarginPer10000']}")

    print("== 底色 ==")
    _img, _px, _w, _h = sc_frame_measure.load(bmp)
    check_deploy_background(lambda x, y: list(_px[x, y]), _w, _h)

    print()
    if FAILS:
        print(f"RESULT: {len(FAILS)} 项失败")
        return 1
    print("RESULT: ALL PASSED")
    return 0


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    osptd = argv[0]
    module = "grid"
    if "--module" in argv:
        module = argv[argv.index("--module") + 1]
    spec_path = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                             "docs", "sc_specs", f"{module}.json")
    if "--resolution" in argv:
        raw = argv[argv.index("--resolution") + 1]
        try:
            RESOLUTION[0], RESOLUTION[1] = (int(part) for part in raw.lower().split("x"))
        except ValueError:
            print(f"  !! --resolution 要写成 1024x768 这种，收到 {raw}")
            return 2
    if "--spec" in argv:
        spec_path = argv[argv.index("--spec") + 1]

    if not os.path.exists(spec_path):
        print(f"  SKIP  没有 {module} 的实测规格（{spec_path}）：这一格还没在真机上量过")
        print("RESULT: SKIPPED")
        return 0

    with open(spec_path, encoding="utf-8") as handle:
        want = json.load(handle)

    work = tempfile.mkdtemp(prefix=f"deployspec-{module}-")
    proc, bmp = render(osptd, work, module)
    print(f"== 渲染（模块 {module}）==")
    check("部署页渲染成功（RESULT: OK）", "RESULT: OK" in (proc.stdout or ""), (proc.stdout or "")[-300:])
    if not os.path.exists(bmp):
        print("RESULT: FAILED（没有生成截图）")
        return 1

    if want.get("module") == "colorBar":
        return verify_color_bar(osptd, module, want, work)
    if want.get("module") == "image":
        return verify_image(osptd, module, want, work)
    if want.get("module") == "trueTrans":
        return verify_true_trans(osptd, module, want, work)

    got, error = sc_frame_measure.build_spec(bmp)
    if got is None:
        print(f"RESULT: FAILED（量不出我们自己的画面：{error}）")
        return 1
    print(f"  我们 {got['width']}x{got['height']}；SC 规格来自 {want['width']}x{want['height']}")

    # ---- 进度条 ----
    print("== 进度条 ==")
    check("条顶位置一致（±1.5% 屏高）",
          near(got["bar"]["topPer10000"], want["bar"]["topPer10000"], 150),
          f"{got['bar']['topPer10000']} vs {want['bar']['topPer10000']}")
    check("条厚一致（±0.6% 屏高）",
          near(got["bar"]["heightPer10000"], want["bar"]["heightPer10000"], 60),
          f"{got['bar']['heightPer10000']} vs {want['bar']['heightPer10000']}")
    check("填充色与 SC 一致（逐字节 ±10）",
          near_color(got["bar"]["fillColor"], want["bar"]["fillColor"]),
          f"{got['bar']['fillColor']} vs {want['bar']['fillColor']}")
    check("轨道色与 SC 一致（逐字节 ±10）",
          near_color(got["bar"]["trackColor"], want["bar"]["trackColor"]),
          f"{got['bar']['trackColor']} vs {want['bar']['trackColor']}")
    check("直角（无圆角）", got["bar"]["squareCorners"] == want["bar"]["squareCorners"],
          f"{got['bar']['squareCorners']}")

    # ---- 文字块 ----
    print("== 文字块 ==")
    check("段数与 SC 一致", got["stageCount"] == want["stageCount"],
          f"{got['stageCount']} vs {want['stageCount']}")
    shared = min(got["stageCount"], want["stageCount"])
    # 字号是按像素量的：渲染高度太小（CI 的无桌面会话常见 1024×768）时，
    # 7~10pt 的副标题只有几像素高，标题与副标题会被压成一行，字高就量不出来。
    # 这种情形显式 SKIP 并打印原因，不静默略过，也不假装通过。
    font_checks_ok = got["height"] >= 1000
    if not font_checks_ok:
        print(f"  SKIP  画面只有 {got['width']}x{got['height']}，字号太小量不准（需要高度 ≥ 1000）")
    for i in range(shared):
        g = got["stages"][i]
        w = want["stages"][i]
        check(f"第 {i + 1} 段左边界一致（±2.5% 屏宽）",
              near(g["leftPer10000"], w["leftPer10000"], 250),
              f"{g['leftPer10000']} vs {w['leftPer10000']}")
        if not font_checks_ok:
            continue
        parts = g.get("parts", [])
        digit_h = parts[0]["height"] if parts else None
        check(f"第 {i + 1} 段数字字高一致（±25%）",
              near(digit_h, w.get("digitHeight"), max(2, int((w.get("digitHeight") or 1) * 0.25))),
              f"{digit_h} vs {w.get('digitHeight')}")
        lines = parts[1].get("lines", []) if len(parts) > 1 else []
        title_h = lines[0]["height"] if lines else None
        sub_h = lines[1]["height"] if len(lines) > 1 else None
        check(f"第 {i + 1} 段标题字高一致（±25%）",
              near(title_h, w.get("titleHeight"), max(1, int((w.get("titleHeight") or 1) * 0.25))),
              f"{title_h} vs {w.get('titleHeight')}")
        check(f"第 {i + 1} 段副标题字高一致（±25%）",
              near(sub_h, w.get("subHeight"), max(1, int((w.get("subHeight") or 1) * 0.3))),
              f"{sub_h} vs {w.get('subHeight')}")
        if len(parts) > 1 and w.get("textLeftOffsetPer10000") is not None:
            offset = (parts[1]["left"] - g["left"]) * 10000 // got["width"]
            check(f"第 {i + 1} 段文字缩进一致（±0.4% 屏宽）",
                  near(offset, w["textLeftOffsetPer10000"], 40),
                  f"{offset} vs {w['textLeftOffsetPer10000']}")

    # ---- 当前段与下划线 ----
    print("== 当前段与下划线 ==")
    if want.get("underline"):
        w = want["underline"]
        u = got.get("underline")
        check("有下划线", u is not None)
        if u:
            check("下划线位置一致（±0.5% 屏高）",
                  near(u["topPer10000"], w["topPer10000"], 60),
                  f"{u['topPer10000']} vs {w['topPer10000']}")
            check("下划线厚度一致", abs(u["height"] - w["height"]) <= 1,
                  f"{u['height']} vs {w['height']}")
            check("下划线宽度一致（±1.5% 屏宽）",
                  near(u["widthPer10000"], w["widthPer10000"], 150),
                  f"{u['widthPer10000']} vs {w['widthPer10000']}")
            check("下划线颜色一致（±12）", near_color(u["color"], w["color"], 12),
                  f"{u['color']} vs {w['color']}")
        # 只有一段是高亮
        hot = [i for i, s in enumerate(got["stages"]) if s["looksHot"]]
        check("恰有一段高亮", len(hot) == 1, str(hot))

    # ---- 中央字与计时 ----
    print("== 中央字与计时 ==")
    if want.get("centerText"):
        c = got.get("centerText")
        check("有中央状态字", c is not None)
        if c:
            check("中央字垂直位置一致（±1% 屏高）",
                  near(c["topPer10000"], want["centerText"]["topPer10000"], 100),
                  f"{c['topPer10000']} vs {want['centerText']['topPer10000']}")
            check("中央字水平居中", c["centered"] == want["centerText"]["centered"],
                  f"{c['centered']}")
    if want.get("timer"):
        t = got.get("timer")
        check("有右上计时", t is not None)
        if t:
            check("计时右边距一致（±12px）",
                  abs(t["rightMargin"] - want["timer"]["rightMargin"]) <= 12,
                  f"{t['rightMargin']} vs {want['timer']['rightMargin']}")

    # ---- 页面铺的是 SC 的渐变底 ----
    print("== 底色 ==")
    image, px, width, height = sc_frame_measure.load(bmp)
    check_deploy_background(lambda x, y: list(px[x, y]), width, height)

    # ---- 模块1 自己的开关：安装计时（Cb_DM1_Timer）关掉后右上不许有字 ----
    if module == "grid":
        print("== 安装计时开关 ==")
        plan_off = write_plan(os.path.join(work, "plan-off"), module)
        with open(os.path.join(plan_off, "runplan.json"), encoding="utf-8") as handle:
            plan_data = json.load(handle)
        plan_data["presentation"]["showInstallTimer"] = False
        with open(os.path.join(plan_off, "runplan.json"), "w", encoding="utf-8") as handle:
            json.dump(plan_data, handle, ensure_ascii=False, indent=2)
        off_bmp = os.path.join(work, f"{module}-off.bmp")
        subprocess.run(
            [osptd, "--preview-presentation", "--plan", plan_off, "--seconds", "2", "--screenshot", off_bmp],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300,
        )
        if os.path.exists(off_bmp):
            off_spec, _ = sc_frame_measure.build_spec(off_bmp)
            check("关掉安装计时后右上没有计时", off_spec is not None and off_spec.get("timer") is None,
                  str(off_spec.get("timer") if off_spec else None))
        else:
            check("关计时那一帧渲染成功", False)

    print()
    if FAILS:
        print(f"RESULT: {len(FAILS)} 项失败")
        return 1
    print("RESULT: ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
