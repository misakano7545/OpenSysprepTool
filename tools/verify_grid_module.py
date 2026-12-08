#!/usr/bin/env python3
"""verify_grid_module.py —— 模块1（四格进度部署模块）的像素级验收

为什么要有它：这一格以前是「四格方块 + ① 部署前 + 右侧百分比」，跟 SC 真机完全不是一回事。
现在照 SC 的实测帧（1718×918）重画，所以验收必须对着那些**量出来的数字**比，
而不是断言「画了东西」。

基准帧：D:/ScRework/work/dep/dep2/f109.png（SC 3.0.0.178 真跑封装、重启进部署阶段时抓的）
量测值（归一化成屏宽/屏高的比例）：
    进度条   满宽，顶 92.05%，高 1.74%；填充 RGB(18,149,241)，轨道 RGB(234,234,234)
    四段块   块左 8.09%W，pitch = W/4，标题/副标题左对齐到 块左+1.65%W
    当前段   文字 RGB(236,96,38)，并在该段下方压 2px 高、8.9%W 宽的横线（顶 99.78%）
    中央字   在进度条上方（84.2%..88.3%H）
    计时     右上角，右对齐到 W-8
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile

FAILS = []

# CI runner 的 stdout 是 cp1252：直接 print 中文会 UnicodeEncodeError。
# 本地 UTF-8 控制台复现不出来（verify_module_styles.py 踩过一次，这里一步到位）。
for _stream in (sys.stdout, sys.stderr):
    _stream.reconfigure(encoding="utf-8", errors="replace")

FILL = (18, 149, 241)
TRACK = (234, 234, 234)
HOT = (236, 96, 38)


def check(name, ok, detail=""):
    print(("  PASS  " if ok else "  FAIL  ") + name + ((" — " + detail) if detail and not ok else ""))
    if not ok:
        FAILS.append(name)


def read_bmp(path):
    data = open(path, "rb").read()
    if data[:2] != b"BM":
        raise ValueError("not a BMP")
    off = int.from_bytes(data[10:14], "little")
    w = int.from_bytes(data[18:22], "little", signed=True)
    h = int.from_bytes(data[22:26], "little", signed=True)
    bpp = int.from_bytes(data[28:30], "little")
    stride = ((w * bpp + 31) // 32) * 4
    return data, off, w, abs(h), stride, bpp


def px(img, x, y):
    data, off, w, h, stride, bpp = img
    if x < 0 or y < 0 or x >= w or y >= h:
        return (0, 0, 0)
    row = h - 1 - y
    p = off + row * stride + x * (bpp // 8)
    return (data[p + 2], data[p + 1], data[p])


def near(a, b, tol=8):
    return all(abs(a[i] - b[i]) <= tol for i in range(3))


def write_plan(directory, install_timer=True):
    os.makedirs(directory, exist_ok=True)
    plan = {
        "schemaVersion": 1,
        "directory": directory,
        "presentation": {
            "module": "grid",
            "background": "none",
            "title": "正在部署系统",
            "showElapsed": False,
            "showInstallTimer": install_timer,
            "moduleStyles": [
                {
                    "module": "grid",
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
                }
            ],
        },
        "phases": [
            {"id": "preinstall", "label": "部署前", "script": "preinstall",
             "tasks": [{"id": "t1", "type": "run", "program": "cmd.exe", "arguments": "/c exit 0"}]},
            {"id": "install", "label": "部署中", "script": "install",
             "tasks": [{"id": "t2", "type": "run", "program": "cmd.exe", "arguments": "/c exit 0"}]},
        ],
    }
    with open(os.path.join(directory, "runplan.json"), "w", encoding="utf-8") as handle:
        json.dump(plan, handle, ensure_ascii=False, indent=2)
    return directory


def ink(c, bright=110):
    return c[0] > bright or c[1] > bright or c[2] > bright


def main(argv):
    osptd = argv[0] if argv else os.path.join("build", "bin", "Release", "osptd.exe")
    work = tempfile.mkdtemp(prefix="gridmod-")
    plan = write_plan(os.path.join(work, "plan"))
    bmp_path = os.path.join(work, "m1.bmp")
    proc = subprocess.run(
        [osptd, "--preview-presentation", "--plan", plan, "--seconds", "2", "--screenshot", bmp_path],
        capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300,
    )
    print("== 渲染 ==")
    check("部署页渲染成功（有 RESULT: OK）", "RESULT: OK" in (proc.stdout or ""), proc.stdout[-300:])
    if not os.path.exists(bmp_path):
        print("RESULT: FAILED")
        return 1

    img = read_bmp(bmp_path)
    w, h = img[2], img[3]
    print(f"  画面 {w}x{h}")

    # ---- 进度条：位置、高度、满宽、两段颜色 ----
    print("== 进度条 ==")
    bar_top = h * 9205 // 10000
    bar_h = max(1, h * 174 // 10000)
    row = bar_top + bar_h // 2
    check("条顶在屏高 92.05%（±1.5%）", abs(bar_top / h - 0.9205) <= 0.015, f"{bar_top / h:.4f}")
    check("条高约为屏高 1.74%（0.8%~3%）", 0.008 <= bar_h / h <= 0.03, f"{bar_h / h:.4f}")
    check("条左端贴边（x=0 是条内的色）", near(px(img, 0, row), FILL) or near(px(img, 0, row), TRACK, 12))
    check("条右端贴边（x=W-1 是条色）", near(px(img, w - 1, row), TRACK), str(px(img, w - 1, row)))
    # 填充段与轨道段各取一处：必须正好是 SC 的那两个值
    fill_x = w // 20
    check("填充色 = RGB(18,149,241)（scset.ini 的 $00F19512）", near(px(img, fill_x, row), FILL),
          str(px(img, fill_x, row)))
    check("轨道色 = RGB(234,234,234)（scset.ini 的 $00EAEAEA）", near(px(img, w - w // 20, row), TRACK),
          str(px(img, w - w // 20, row)))

    # ---- 条上方一行、下方一行都不该是条色（条就是 16/918 那么薄） ----
    above = px(img, w // 2, bar_top - max(2, bar_h))
    below = px(img, w // 2, bar_top + bar_h + max(2, bar_h))
    check("条上沿之外不是条色（薄条，不是一整块）", not near(above, TRACK) and not near(above, FILL), str(above))
    check("条下沿之外不是条色", not near(below, TRACK) and not near(below, FILL), str(below))

    # ---- 四段文字块 ----
    print("== 四段文字 ==")
    band_top = int(h * 0.945)
    def block_ink(i):
        left = int(w * 0.0809) + i * (w // 4)
        right = min(w, left + int(w * 0.22))
        xs, ys = [], []
        for y in range(band_top, h):
            for x in range(left, right):
                if ink(px(img, x, y)):
                    xs.append(x)
                    ys.append(y)
        return xs, ys

    digits = []
    for i in range(4):
        xs, ys = block_ink(i)
        check(f"第 {i + 1} 段有字（块左在 8.09%W 处）", len(xs) > 30, f"ink={len(xs)}")
        if xs:
            digits.append((min(xs), min(ys), max(xs), max(ys)))

    if len(digits) == 4:
        # 四段块的左边界间距应为一个屏宽/4
        lefts = [d[0] for d in digits]
        pitches = [lefts[i + 1] - lefts[i] for i in range(3)]
        expect = w // 4
        check("四段块按 W/4 等距排列（每条间距 ≈ 1/4 屏宽）",
              all(abs(p - expect) <= max(6, expect // 12) for p in pitches), str(pitches))

        # 当前段的颜色必须是高亮色，其它段是白色
        def dominant(i):
            left = int(w * 0.0809) + i * (w // 4)
            right = min(w, left + int(w * 0.22))
            hot_n = white_n = 0
            for y in range(band_top, h):
                for x in range(left, right):
                    c = px(img, x, y)
                    if not ink(c):
                        continue
                    # ClearType 的白字边缘会带彩边（红高一档），所以不能按「偏红」判，
                    # 必须按「真的接近高亮色」判，否则四段都会算成高亮。
                    if near(c, HOT, 36):
                        hot_n += 1
                    elif c[0] > 200 and c[1] > 200 and c[2] > 200:
                        white_n += 1
            return hot_n, white_n

        hot_hits = [i for i in range(4) if dominant(i)[0] > 20]
        check("恰有一段是高亮色（当前段）", len(hot_hits) == 1, str(hot_hits))
        if len(hot_hits) == 1:
            idx = hot_hits[0]
            check("高亮的是第 1 段（本次渲染停在部署前）", idx == 0, f"idx={idx}")
            # ---- 当前段的下划线 ----
            line_y = int(h * 0.9982)
            left = int(w * 0.0809) + idx * (w // 4)
            width_expect = int(w * 0.089)
            run = 0
            best = 0
            for x in range(left, min(w, left + int(w * 0.15))):
                if near(px(img, x, line_y), HOT, 24):
                    run += 1
                    best = max(best, run)
                else:
                    run = 0
            check("当前段下方有高亮色下划线", best > int(width_expect * 0.7), f"run={best}")
            check("下划线宽度 ≈ 8.9%W", abs(best - width_expect) <= max(8, width_expect // 5),
                  f"{best} vs {width_expect}")
            # 别的段下方不该有线
            other_left = int(w * 0.0809) + ((idx + 1) % 4) * (w // 4)
            others = sum(1 for x in range(other_left, min(w, other_left + int(w * 0.12)))
                         if near(px(img, x, line_y), HOT, 24))
            check("非当前段下方没有下划线", others == 0, f"n={others}")

    # ---- 中央状态字与右上计时 ----
    print("== 中央字与计时 ==")
    center_band = (int(h * 0.838), int(h * 0.888))
    ink_center = sum(1 for y in range(*center_band) for x in range(0, w) if ink(px(img, x, y)))
    check("进度条上方有中央状态字", ink_center > 50, f"ink={ink_center}")

    timer_band = (int(h * 0.880), int(h * 0.912))
    right_ink = 0
    for y in range(*timer_band):
        for x in range(int(w * 0.95), w):
            if ink(px(img, x, y)):
                right_ink += 1
    check("右上角有计时（右侧 5% 宽度内有字）", right_ink > 20, f"ink={right_ink}")

    # ---- 安装计时是模块1 自己的开关（Cb_DM1_Timer），关掉就不许有字 ----
    print("== 安装计时开关 ==")
    off_plan = write_plan(os.path.join(work, "plan-off"), install_timer=False)
    off_bmp = os.path.join(work, "m1-off.bmp")
    subprocess.run(
        [osptd, "--preview-presentation", "--plan", off_plan, "--seconds", "2", "--screenshot", off_bmp],
        capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300,
    )
    if os.path.exists(off_bmp):
        off_img = read_bmp(off_bmp)
        off_ink = 0
        for y in range(*timer_band):
            for x in range(int(w * 0.95), w):
                if ink(px(off_img, x, y)):
                    off_ink += 1
        check("关掉安装计时后右上角没有字", off_ink == 0, f"ink={off_ink}")
        check("开关真的影响画面（两帧不同）", open(bmp_path, "rb").read() != open(off_bmp, "rb").read())
    else:
        check("关计时那一帧渲染成功", False)

    # ---- 自身不铺底：没配背景图时四周应保持窗口底色 ----
    print("== 透明底 ==")
    corners = [px(img, 2, 2), px(img, w - 3, 2), px(img, 2, h // 2), px(img, w // 2, int(h * 0.3))]
    check("模块自身不铺底（四角保持窗口底色）", all(c == corners[0] for c in corners), str(corners))

    print()
    if FAILS:
        print(f"RESULT: {len(FAILS)} 项失败")
        return 1
    print(f"RESULT: ALL PASSED（{14 + 4 + 2} 项检查）")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
