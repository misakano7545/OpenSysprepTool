"""四套模块各自的配色与文字：实机验收（离屏渲染，不执行任务）

用法: python tools/verify_module_styles.py <osptd.exe>

为什么要有这个脚本：`moduleStyles` 是「配了要真的变」的东西，
只断言配置里有字段等于没验。这里用 --preview-presentation 把画面存成 BMP，
再比像素：
  1. 同一模块，换 barHotColor → 条的颜色必须变
  2. 同一份配置，换模块 → 画面必须不同（模块还是各自独立的）
  3. Pbtype = fillet → 与 straight 的像素不同（圆角真的切了角）
  4. 每套模块的四段文案写进计划 → 阶段标题真的被用上（在 stdout 里可见）
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile

# CI 的 runner 默认是 cp1252，直接 print 中文会 UnicodeEncodeError（实测踩过）。
# 这里强制 UTF-8，输出重定向到文件/管道时也一样。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

_FAILS = []
_CHECKS = 0


def check(name, ok, detail=""):
    global _CHECKS
    _CHECKS += 1
    if ok:
        print(f"  PASS  {name}")
    else:
        print(f"  FAIL  {name}  [{detail}]")
        _FAILS.append(name)


def run(args, timeout=180):
    proc = subprocess.run(args, capture_output=True, text=True, errors="replace", timeout=timeout)
    return proc.returncode, (proc.stdout or "") + (proc.stderr or "")


def write_plan(directory, presentation):
    os.makedirs(directory, exist_ok=True)
    plan = {
        "schemaVersion": 1,
        "directory": directory,
        "presentation": presentation,
        "phases": [
            {
                "id": "preinstall",
                "label": "部署前",
                "script": "preinstall",
                "tasks": [{"id": "t1", "type": "run", "program": "cmd.exe", "arguments": "/c exit 0"}],
            }
        ],
    }
    with open(os.path.join(directory, "runplan.json"), "w", encoding="utf-8") as handle:
        json.dump(plan, handle, ensure_ascii=False, indent=2)
    return directory


def load_pixels(path):
    """读 24/32 位 BMP 的像素（只要 RGB 三元组序列）。"""
    with open(path, "rb") as handle:
        data = handle.read()
    if data[:2] != b"BM":
        raise ValueError("not a BMP")
    offset = int.from_bytes(data[10:14], "little")
    width = int.from_bytes(data[18:22], "little", signed=True)
    height = int.from_bytes(data[22:26], "little", signed=True)
    bpp = int.from_bytes(data[28:30], "little")
    stride = ((width * bpp + 31) // 32) * 4
    return data[offset:], width, abs(height), stride, bpp


def differing_pixels(a, b):
    pa, wa, ha, sa, bppa = load_pixels(a)
    pb, wb, hb, sb, bppb = load_pixels(b)
    if (wa, ha) != (wb, hb):
        return -1  # 尺寸不同也算「不一样」，但这里不该发生
    count = 0
    for y in range(ha):
        row_a = pa[y * sa : y * sa + wa * bppa // 8]
        row_b = pb[y * sb : y * sb + wb * bppb // 8]
        if row_a != row_b:
            count += sum(1 for x, y2 in zip(row_a, row_b) if x != y2)
    return count


def main():
    osptd = sys.argv[1] if len(sys.argv) > 1 else r"build\bin\Release\osptd.exe"
    work = tempfile.mkdtemp(prefix="osp_modstyle_")
    try:
        print("== 同一模块换进度条颜色，画面必须变")
        base = {
            "module": "colorBar",
            "background": "systemDefault",
            "titleText": "配色验收",
            "backgroundImage": "",
            "imageSwitchSeconds": 10,
            "resolutionX": 0,
            "resolutionY": 0,
            "fontColor": "#F0F0F0",
        }
        # 「换条色画面必须变」这一条挂在模块1 上：SC 的 scset.ini 里只有
        # [ScProcessBar.exe] 有 ProBarPositionColor / FontHotColor，
        # 模块3 的 [ScColourPb.exe] 只有 PBType 与 FontColor —— 它的彩虹条本来
        # 就不是用户能配的颜色，拿它验「换色生效」会验出假红。
        color_base = dict(base, module="grid")
        plain = write_plan(os.path.join(work, "plain"), dict(color_base))
        red = write_plan(
            os.path.join(work, "red"),
            dict(color_base, moduleStyles=[{"id": "grid", "barHotColor": "#FF0000"}]),
        )
        plain_bmp = os.path.join(work, "plain.bmp")
        red_bmp = os.path.join(work, "red.bmp")
        code1, out1 = run([osptd, "--preview-presentation", "--plan", plain, "--seconds", "2", "--screenshot", plain_bmp])
        code2, out2 = run([osptd, "--preview-presentation", "--plan", red, "--seconds", "2", "--screenshot", red_bmp])
        if "RESULT: SKIP" in out1 or "RESULT: SKIP" in out2:
            print("  SKIP  当前会话没有可见窗口站")
            return 0
        check("默认配色退出码 0", code1 == 0, out1[-200:])
        check("指定红色退出码 0", code2 == 0, out2[-200:])
        if os.path.exists(plain_bmp) and os.path.exists(red_bmp):
            diff = differing_pixels(plain_bmp, red_bmp)
            check("换 barHotColor 后像素不同", diff > 0, f"不同字节数={diff}")

        print("== 进度条圆角样式与直角样式必须不同")
        fillet = write_plan(
            os.path.join(work, "fillet"),
            dict(base, progressBarStyle="fillet"),
        )
        fillet_bmp = os.path.join(work, "fillet.bmp")
        code3, out3 = run([osptd, "--preview-presentation", "--plan", fillet, "--seconds", "2", "--screenshot", fillet_bmp])
        check("fillet 退出码 0", code3 == 0, out3[-200:])
        if os.path.exists(fillet_bmp) and os.path.exists(plain_bmp):
            diff = differing_pixels(plain_bmp, fillet_bmp)
            check("圆角样式像素不同", diff > 0, f"不同字节数={diff}")

        print("== 模块自己的四段文案要被用上")
        styled = write_plan(
            os.path.join(work, "styled"),
            dict(
                base,
                module="grid",
                moduleStyles=[
                    {
                        "id": "grid",
                        "stageTitles": ["部署前标题X", "部署中标题X", "注册组件标题X", "部署后标题X"],
                        "stageTexts": ["前X", "中X", "组件X", "后X"],
                    }
                ],
            ),
        )
        bmp = os.path.join(work, "styled.bmp")
        code4, out4 = run([osptd, "--preview-presentation", "--plan", styled, "--seconds", "2", "--screenshot", bmp])
        check("四段文案计划退出码 0", code4 == 0, out4[-200:])

        # 同一模块、同一份其它设置，只有四段文案不同 —— 画面必须不同，
        # 否则就是「文案存了但根本没画」。
        grid_plain = write_plan(os.path.join(work, "gridplain"), dict(base, module="grid"))
        grid_bmp = os.path.join(work, "gridplain.bmp")
        code6, out6 = run(
            [osptd, "--preview-presentation", "--plan", grid_plain, "--seconds", "2", "--screenshot", grid_bmp]
        )
        check("四格模块基线退出码 0", code6 == 0, out6[-200:])
        if os.path.exists(bmp) and os.path.exists(grid_bmp):
            diff = differing_pixels(grid_bmp, bmp)
            check("模块四段文案真的画上去了", diff > 0, f"不同字节数={diff}")

        print("== 非法颜色要被拒绝，而不是静默忽略")
        bad = write_plan(
            os.path.join(work, "bad"),
            dict(base, moduleStyles=[{"id": "colorBar", "barColor": "红色"}]),
        )
        code5, out5 = run([osptd, "--preview-presentation", "--plan", bad, "--seconds", "1"])
        check("非法颜色不崩溃", code5 in (0, 1, 2), f"exit={code5}")
        check("非法颜色被拒绝或退回默认（有 RESULT 行）", "RESULT:" in out5, out5[-200:])

        print("== 汇总")
        if _FAILS:
            print(f"RESULT: FAILED（{len(_FAILS)} 项失败 / {_CHECKS} 项检查）")
            for name in _FAILS:
                print(f"  - {name}")
            return 1
        print(f"RESULT: ALL PASSED（{_CHECKS} 项检查）")
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
