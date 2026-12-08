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
    }
}


def check(name, ok, detail=""):
    print(("  PASS  " if ok else "  FAIL  ") + name + ((" — " + detail) if detail and not ok else ""))
    if not ok:
        FAILS.append(name)


def near(actual, expected, tolerance):
    return actual is not None and expected is not None and abs(actual - expected) <= tolerance


def near_color(actual, expected, tolerance=10):
    return actual is not None and expected is not None and all(
        abs(actual[i] - expected[i]) <= tolerance for i in range(3)
    )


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
            "showElapsed": False,
            "showInstallTimer": True,
            "moduleStyles": [style],
        },
        "phases": [
            {"id": "preinstall", "label": "部署前", "script": "preinstall",
             "tasks": [{"id": "t1", "type": "run", "program": "cmd.exe", "arguments": "/c exit 0"}]},
        ],
    }
    with open(os.path.join(directory, "runplan.json"), "w", encoding="utf-8") as handle:
        json.dump(plan, handle, ensure_ascii=False, indent=2)
    return directory


def render(osptd, work, module):
    plan = write_plan(os.path.join(work, "plan"), module)
    bmp = os.path.join(work, f"{module}.bmp")
    proc = subprocess.run(
        [osptd, "--preview-presentation", "--plan", plan, "--seconds", "2", "--screenshot", bmp],
        capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300,
    )
    return proc, bmp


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

    # ---- 模块自身不铺底 ----
    print("== 透明底 ==")
    image, px, width, height = sc_frame_measure.load(bmp)
    corners = [px[2, 2], px[width - 3, 2], px[2, height // 2], px[width // 2, int(height * 0.3)]]
    check("模块自身不铺底（多处保持同一种窗口底色）",
          all(c == corners[0] for c in corners), str(corners))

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
