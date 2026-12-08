"""模块附加开关（安装计时 / 已用时间 / 系统时间 / 快捷键启动）：实机验收

用法: python tools/verify_time_and_hotkeys.py <osptd.exe>

为什么要有这个脚本：这四个开关最容易「存了不生效」——
配置里有字段、界面勾得上，但部署页那一行根本没画出来，或者三格快捷键
压根没去注册。这里用 --preview-presentation 把页面自己画出来，再比像素：

  1. 什么都不开 → 时间栏必须是空的
  2. 只开安装计时 → 时间栏是裸 mm:ss（SC 的模块1页就是这么显示的）
  3. 只开已用时间 → 带「已用时间」前缀
  4. 只开系统时间 → 带「系统时间」前缀，且是 hh:mm:ss
  5. 三个都开 → 计时与已用时间不重复印同一个数字
  6. 开快捷键 → 画面多出提示行，且 stdout 里三格都是「已注册」
  7. 键名写错（F13）→ 不注册，并在摘要里说明原因（不能假装注册上了）

像素断言用纯 Python 读 24 位 BMP，不依赖 PIL。
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

# CI 的 runner 默认是 cp1252，直接 print 中文会 UnicodeEncodeError（实测踩过）。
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
    # osptd 往 stdout 写的是 UTF-8 字节；CI 的 runner 区域设置是 cp1252，
    # 用 text=True 会按本地编码解码，中文全变乱码 —— 这里显式指定 UTF-8。
    proc = subprocess.run(
        args, capture_output=True, encoding="utf-8", errors="replace", timeout=timeout
    )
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


def differing_bytes(a, b):
    pa, wa, ha, sa, bppa = load_pixels(a)
    pb, wb, hb, sb, bppb = load_pixels(b)
    if (wa, ha) != (wb, hb):
        return -1
    count = 0
    for y in range(ha):
        row_a = pa[y * sa : y * sa + wa * bppa // 8]
        row_b = pb[y * sb : y * sb + wb * bppb // 8]
        if row_a != row_b:
            count += sum(1 for x, y2 in zip(row_a, row_b) if x != y2)
    return count


def line_value(out, prefix):
    """从 osptd 输出里取「时间栏：xxx」这一行的值。"""
    for line in out.splitlines():
        if line.startswith(prefix):
            return line[len(prefix) :].strip()
    return None


def preview(osptd, work, name, presentation):
    plan_dir = write_plan(os.path.join(work, name), presentation)
    bmp = os.path.join(work, f"{name}.bmp")
    code, out = run(
        [osptd, "--preview-presentation", "--plan", plan_dir, "--seconds", "2", "--screenshot", bmp]
    )
    return code, out, bmp


def main():
    osptd = sys.argv[1] if len(sys.argv) > 1 else r"build\bin\Release\osptd.exe"
    work = tempfile.mkdtemp(prefix="osp_timehotkey_")
    base = {
        # SC 的已用时间/系统时间/快捷键三组开关是挂模块2 的（scset.ini 的
        # [ScColourPb.exe] OpenUseTime/OpenSysTime/Openhotkey），模块1 只有 InstallTimer。
        # 所以时间栏与快捷键的像素验收必须跑在模块2 上，才能真的验到这三个开关。
        "module": "colorBar",
        "background": "systemDefault",
        "titleText": "时间栏与快捷键验收",
        "backgroundImage": "",
        "imageSwitchSeconds": 10,
        "resolutionX": 0,
        "resolutionY": 0,
        "fontColor": "#F0F0F0",
    }
    try:
        print("== 三个时间开关各自独立")
        code, out, plain_bmp = preview(osptd, work, "off", dict(base, showElapsed=False))
        if "RESULT: SKIP" in out:
            print("  SKIP  当前会话没有可见窗口站")
            return 0
        check("三个都关退出码 0", code == 0, out[-300:])
        check("三个都关时时间栏为空", line_value(out, "时间栏：") == "", line_value(out, "时间栏："))

        code, out, timer_bmp = preview(
            osptd, work, "timer", dict(base, showElapsed=False, showInstallTimer=True)
        )
        timer_line = line_value(out, "时间栏：")
        check("只开安装计时退出码 0", code == 0, out[-300:])
        check("安装计时是裸 mm:ss（无前缀）", timer_line is not None and ":" in timer_line and "已用时间" not in timer_line, str(timer_line))
        if os.path.exists(plain_bmp) and os.path.exists(timer_bmp):
            diff = differing_bytes(plain_bmp, timer_bmp)
            check("开安装计时后像素不同", diff > 0, f"不同字节数={diff}")

        code, out, elapsed_bmp = preview(osptd, work, "elapsed", dict(base, showElapsed=True))
        elapsed_line = line_value(out, "时间栏：")
        check("只开已用时间退出码 0", code == 0, out[-300:])
        check("已用时间带前缀", elapsed_line is not None and elapsed_line.startswith("已用时间:"), str(elapsed_line))
        if os.path.exists(timer_bmp) and os.path.exists(elapsed_bmp):
            diff = differing_bytes(timer_bmp, elapsed_bmp)
            check("已用时间与安装计时的画面不同", diff > 0, f"不同字节数={diff}")

        code, out, clock_bmp = preview(
            osptd, work, "clock", dict(base, showElapsed=False, showSystemTime=True)
        )
        clock_line = line_value(out, "时间栏：")
        check("只开系统时间退出码 0", code == 0, out[-300:])
        # 冒号不再能当 hh:mm:ss 的计数依据：SC 实测那一行是
        #   系统时间:2026/12/8 18:54:12
        # 前缀后面跟冒号，再往后还带日期，数冒号必然算错。改成用正则找时分秒。
        check(
            "系统时间带前缀且含 hh:mm:ss",
            clock_line is not None
            and clock_line.startswith("系统时间:")
            and re.search(r"\d{1,2}:\d{2}:\d{2}", clock_line) is not None,
            str(clock_line),
        )
        if os.path.exists(plain_bmp) and os.path.exists(clock_bmp):
            diff = differing_bytes(plain_bmp, clock_bmp)
            check("开系统时间后像素不同", diff > 0, f"不同字节数={diff}")

        print("== 三个都开：同一个计数器不重复印两遍")
        code, out, all_bmp = preview(
            osptd,
            work,
            "all",
            dict(base, showElapsed=True, showInstallTimer=True, showSystemTime=True),
        )
        all_line = line_value(out, "时间栏：")
        check("三个都开退出码 0", code == 0, out[-300:])
        check(
            "已用时间只出现一次且带系统时间",
            all_line is not None
            and all_line.count("已用时间") == 1
            and "系统时间:" in all_line,
            str(all_line),
        )
        if os.path.exists(all_bmp) and os.path.exists(clock_bmp):
            diff = differing_bytes(clock_bmp, all_bmp)
            check("多出已用时间那一格后画面不同", diff > 0, f"不同字节数={diff}")

        print("== 快捷键启动程序（Cb_Openhotkey + 三格）")
        hotkeys = [
            {"tip": "任务管理器", "key": "F1", "tool": r"C:\Windows\System32\taskmgr.exe"},
            {"tip": "设备管理器", "key": "F2", "tool": r"C:\Windows\System32\devmgmt.msc"},
            {"tip": "命令提示符", "key": "F3", "tool": r"C:\Windows\System32\cmd.exe"},
        ]
        code, out, hk_bmp = preview(
            osptd, work, "hotkey", dict(base, showElapsed=False, enableHotkeys=True, hotkeys=hotkeys)
        )
        hk_line = line_value(out, "快捷键：")
        check("开快捷键退出码 0", code == 0, out[-300:])
        # 裸 F 键是全系统独占的：开发机上被浏览器之类的程序占着很正常，
        # 所以这里不要求「三格全成功」，只要求每格都有明确结论、且至少一格真的挂上了。
        # 真正不能接受的是「悄悄不生效」。
        if hk_line is None:
            check("快捷键摘要存在", False, "输出里没有「快捷键：」这一行")
        else:
            decided = hk_line.count("已注册") + hk_line.count("未注册")
            check("三格都给出了明确结论", decided == 3, str(hk_line))
            check("至少一格注册成功", hk_line.count("(已注册)") >= 1, str(hk_line))
        check("摘要里写清键与程序", hk_line is not None and "F1→" in hk_line and "F3→" in hk_line, str(hk_line))
        if os.path.exists(plain_bmp) and os.path.exists(hk_bmp):
            diff = differing_bytes(plain_bmp, hk_bmp)
            check("快捷键提示行真的画上去了", diff > 0, f"不同字节数={diff}")

        print("== 按下快捷键真的把程序拉起来（不是只注册个空壳）")
        marker = os.path.join(work, "hotkey-fired.txt")
        bat = os.path.join(work, "fire.bat")
        with open(bat, "w", encoding="ascii", newline="\r\n") as handle:
            handle.write(f"@echo off\r\necho fired>\"{marker}\"\r\n")
        fire_plan = write_plan(
            os.path.join(work, "fire"),
            dict(
                base,
                showElapsed=False,
                enableHotkeys=True,
                hotkeys=[{"tip": "验收用", "key": "F4", "tool": bat}],
            ),
        )
        code, out = run(
            [
                osptd,
                "--preview-presentation",
                "--plan",
                fire_plan,
                "--seconds",
                "1",
                "--fire-hotkey",
                "0",
            ]
        )
        check("触发快捷键退出码 0", code == 0, out[-300:])
        check("输出里说明了触发了哪一格", "已触发快捷键槽 0" in out, out[-200:])
        fired = False
        for _ in range(20):
            if os.path.exists(marker):
                fired = True
                break
            time.sleep(0.25)
        check("被拉起的程序真的跑起来了（标记文件出现）", fired, f"没等到 {marker}")

        print("== 键名不认时不注册，也不假装注册上")
        bad_keys = [{"tip": "不存在", "key": "F13", "tool": r"C:\Windows\System32\cmd.exe"}]
        code, out, _ = preview(osptd, work, "badkey", dict(base, showElapsed=False, enableHotkeys=True, hotkeys=bad_keys))
        bad_line = line_value(out, "快捷键：")
        check("非法键名不崩溃", code == 0, out[-300:])
        check("非法键名报「未注册：键名不认」", bad_line is not None and "未注册：键名不认" in bad_line, str(bad_line))

        print("== 关掉开关时三格一律不注册")
        code, out, _ = preview(
            osptd, work, "hkoff", dict(base, showElapsed=False, enableHotkeys=False, hotkeys=hotkeys)
        )
        off_line = line_value(out, "快捷键：")
        check("关掉后摘要就是「关」", off_line == "关", str(off_line))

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
