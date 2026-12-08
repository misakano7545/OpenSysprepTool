#!/usr/bin/env python3
"""sc_frame_diff.py —— 拿真机帧和我们的渲染逐像素比（1:1 验收用，不进 CI）

为什么单独做一个：CI 里没有真机帧（帧是几百 KB 的 PNG，只在本地取证目录里），
而「是不是 1:1」这件事只有把两张图叠起来比才能回答。规格驱动的锚点验收能挡住
「位置错了」，挡不住「整块颜色偏了」「半透明没叠对」这类问题。

用法：
    python tools/sc_frame_diff.py --module colorBar --frame work/probe_cb5/dep_10.png \
        --percent 47 --resolution 1718x918 --out work/diff_colorbar.png

输出：整幅与各区域的平均/最大通道误差（0..255），外加一张并排图和一张差分图。
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sc_frame_measure  # noqa: E402

for _stream in (sys.stdout, sys.stderr):
    _stream.reconfigure(encoding="utf-8", errors="replace")


def render(osptd, module, width, height, percent, background="systemDefault"):
    work = tempfile.mkdtemp(prefix=f"scdiff-{module}-")
    plan = {
        "schemaVersion": 1,
        "directory": work,
        "presentation": {
            "module": module,
            "background": background,
            "title": "",
            "showElapsed": module == "colorBar",
            "showInstallTimer": module != "colorBar",
            "showSystemTime": module == "colorBar",
            "enableHotkeys": module == "colorBar",
            "resolutionX": width,
            "resolutionY": height,
            "hotkeys": [
                {"tip": "F1:任务管理器", "key": "F1", "tool": "%windir%\\system32\\taskmgr.exe"},
                {"tip": "F2:设备管理器", "key": "F2", "tool": "%windir%\\system32\\devmgmt.msc"},
                {"tip": "F3:命令提示符", "key": "F3", "tool": "%windir%\\system32\\cmd.exe"},
            ],
            "moduleStyles": [
                {
                    "id": "grid",
                    "fontColor": "#FFFFFF",
                    "fontHotColor": "#EC6026",
                    "barColor": "#EAEAEA",
                    "barHotColor": "#1295F1",
                    "stageTitles": ["初始信息", "安装系统", "注册组件", "完成安装"],
                    "stageTexts": ["收集信息初始化安装", "最小化安装Windows", "注册系统组件及服务", "保存系统设置并重启"],
                }
            ],
        },
        "phases": [
            {"id": "install", "label": "部署中", "script": "x",
             "tasks": [{"id": "t1", "type": "run", "program": "cmd.exe", "arguments": "/c exit 0"}]},
        ],
    }
    plan_dir = os.path.join(work, "plan")
    os.makedirs(plan_dir, exist_ok=True)
    with open(os.path.join(plan_dir, "runplan.json"), "w", encoding="utf-8") as handle:
        json.dump(plan, handle, ensure_ascii=False, indent=2)
    bmp = os.path.join(work, f"{module}.bmp")
    proc = subprocess.run(
        [osptd, "--preview-presentation", "--plan", plan_dir, "--seconds", "2",
         "--percent", str(percent), "--canvas", f"{width}x{height}", "--screenshot", bmp],
        capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300,
    )
    return bmp, proc


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("--osptd", default="build/bin/Release/osptd.exe")
    parser.add_argument("--module", required=True)
    parser.add_argument("--frame", required=True, help="SC 真机帧（PNG）")
    parser.add_argument("--percent", type=int, default=50)
    parser.add_argument("--resolution", default="1718x918")
    parser.add_argument("--out", default="work/diff.png")
    parser.add_argument("--regions", default="", help="JSON 文件：{名字: [x0,y0,x1,y1]}")
    args = parser.parse_args(argv)

    width, height = (int(v) for v in args.resolution.lower().split("x"))
    bmp, proc = render(args.osptd, args.module, width, height, args.percent)
    if not os.path.exists(bmp):
        print("渲染失败：", (proc.stdout or "")[-400:])
        return 1

    _i1, ours, w1, h1 = sc_frame_measure.load(bmp)
    _i2, theirs, w2, h2 = sc_frame_measure.load(args.frame)
    if (w1, h1) != (w2, h2):
        print(f"尺寸不同：我们 {w1}x{h1}，真机帧 {w2}x{h2} —— 换 --resolution 再比")
        return 1

    def stats(x0, y0, x1, y1):
        total = 0
        worst = 0
        count = 0
        for y in range(max(0, y0), min(h1, y1)):
            for x in range(max(0, x0), min(w1, x1)):
                a = ours[x, y]
                b = theirs[x, y]
                d = max(abs(a[0] - b[0]), abs(a[1] - b[1]), abs(a[2] - b[2]))
                total += d
                worst = max(worst, d)
                count += 1
        return (total / count if count else 0.0), worst, count

    print(f"比的是 {args.module}：我们 {w1}x{h1}@{args.percent}% vs {os.path.basename(args.frame)}")
    mean, worst, count = stats(0, 0, w1, h1)
    print(f"  整幅：平均最大通道差 {mean:.1f}，最差 {worst}（{count} 像素）")

    regions = {}
    if args.regions and os.path.exists(args.regions):
        with open(args.regions, encoding="utf-8") as handle:
            regions = json.load(handle)
    for name, box in regions.items():
        mean, worst, count = stats(*box)
        print(f"  {name}: 平均 {mean:.1f}，最差 {worst}（{count} 像素）")

    # 差分图 + 并排图
    try:
        from PIL import Image
    except ImportError:
        print("（没有 Pillow，跳过出图）")
        return 0
    a = Image.open(bmp).convert("RGB")
    b = Image.open(args.frame).convert("RGB")
    diff = Image.new("RGB", a.size)
    da = diff.load()
    pa = a.load()
    pb = b.load()
    for y in range(a.size[1]):
        for x in range(a.size[0]):
            d = max(abs(pa[x, y][i] - pb[x, y][i]) for i in range(3))
            v = min(255, d * 4)
            da[x, y] = (v, v, v)
    side = Image.new("RGB", (a.size[0], a.size[1] * 2 + 8), (20, 20, 20))
    side.paste(b, (0, 0))
    side.paste(a, (0, a.size[1] + 8))
    os.makedirs(os.path.dirname(os.path.abspath(args.out)) or ".", exist_ok=True)
    base = os.path.splitext(args.out)[0]
    side.save(base + "_side.png")
    diff.save(base + "_diff.png")
    print(f"  出图：{base}_side.png（上=真机 下=我们） / {base}_diff.png（亮 = 差得多）")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
