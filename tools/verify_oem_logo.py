"""厂商图片（SC 的 Lab_OemLogo）落点验收

用法: python tools/verify_oem_logo.py <ospt.exe>

为什么要有这个脚本：这张图「落到哪」决定它显不显示，而写错位置的表现是
「什么都没发生」—— 最难查。所以这里按目标系统代次各跑一遍 `--oem-logo`，
直接看文件落没落、落在哪、内容对不对：

  1. Win7/8/8.1（6.1/6.2/6.3）→ <root>\\Web\\Oemlogo.bmp
  2. XP/2003（5.1）→ <root>\\system32\\Oemlogo.bmp + oeminfo.ini
  3. Win10（10.0）→ 不写，RESULT: SKIPPED 并说明原因
  4. 不是 BMP 的文件 → 失败，且不留下半成品
  5. 图特别大 → 仍然铺，但给出「会被缩到固定区域」的提示

注册表那条路脚本不验：写 HKLM 需要管理员，CI 里没有。它由单测覆盖
（用 HKCU 的自检键验证 RegCreateKeyEx/RegSetValueEx 这条路径）。
"""

import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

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


def run(args, timeout=120):
    proc = subprocess.run(args, capture_output=True, encoding="utf-8", errors="replace", timeout=timeout)
    return proc.returncode, (proc.stdout or "") + (proc.stderr or "")


def write_bmp(path, width, height):
    row = ((width * 3 + 3) // 4) * 4
    pixels = bytearray()
    for _ in range(height):
        line = bytearray()
        for _ in range(width):
            line += b"\x30\x40\x50"
        line += b"\x00" * (row - width * 3)
        pixels += line
    header = b"BM" + struct.pack("<IHHI", 54 + len(pixels), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(pixels), 2835, 2835, 0, 0)
    with open(path, "wb") as handle:
        handle.write(header + info + pixels)


def read_file(path):
    with open(path, "rb") as handle:
        return handle.read()


def main():
    ospt = sys.argv[1] if len(sys.argv) > 1 else r"build\bin\Release\ospt.exe"
    work = tempfile.mkdtemp(prefix="osp_oemlogo_")
    try:
        source = os.path.join(work, "logo120.bmp")
        write_bmp(source, 120, 120)
        source_bytes = read_file(source)

        print("== Win7 / 8 / 8.1：%windir%\\Web\\Oemlogo.bmp")
        for major, minor, label in ((6, 1, "Win7"), (6, 2, "Win8"), (6, 3, "Win8.1")):
            root = os.path.join(work, f"root_{major}_{minor}")
            code, out = run([ospt, "--oem-logo", source, "--root", root, "--os-major", str(major), "--os-minor", str(minor)])
            target = os.path.join(root, "Web", "Oemlogo.bmp")
            check(f"{label} 退出码 0", code == 0, out[-300:])
            check(f"{label} 图落在 Web\\Oemlogo.bmp", os.path.isfile(target), target)
            if os.path.isfile(target):
                check(f"{label} 内容与源文件一致", read_file(target) == source_bytes, "字节不同")
            check(f"{label} 输出写着落点", "Web\\Oemlogo.bmp" in out.replace("/", "\\"), out[-300:])
            check(f"{label} 声明要写 OEMInformation\\Logo", "OEMInformation" in out, out[-300:])

        print("== XP / 2003：system32\\Oemlogo.bmp + oeminfo.ini")
        root5 = os.path.join(work, "root_5_1")
        code, out = run([ospt, "--oem-logo", source, "--root", root5, "--os-major", "5", "--os-minor", "1"])
        check("NT5 退出码 0", code == 0, out[-300:])
        check("NT5 图落在 system32\\Oemlogo.bmp", os.path.isfile(os.path.join(root5, "system32", "Oemlogo.bmp")))
        ini_path = os.path.join(root5, "system32", "oeminfo.ini")
        check("NT5 写了 oeminfo.ini", os.path.isfile(ini_path))
        if os.path.isfile(ini_path):
            ini = read_file(ini_path).decode("utf-8", "replace")
            check("oeminfo.ini 有 [General]", "[General]" in ini, ini[:200])
            check("oeminfo.ini 有 Manufacturer", "Manufacturer=" in ini, ini[:200])
            check("oeminfo.ini 有 [Support Information]", "[Support Information]" in ini, ini[:200])
        check("NT5 不碰注册表那条", "OEMInformation" not in out, out[-300:])

        print("== Win10：明确跳过，一个字节都不写")
        root10 = os.path.join(work, "root_10_0")
        code, out = run([ospt, "--oem-logo", source, "--root", root10, "--os-major", "10", "--os-minor", "0"])
        check("Win10 退出码 0（跳过不算失败）", code == 0, out[-300:])
        check("Win10 输出 RESULT: SKIPPED", "RESULT: SKIPPED" in out, out[-300:])
        check("Win10 说明为什么", "系统属性" in out, out[-300:])
        check("Win10 没落任何文件", not os.path.exists(os.path.join(root10, "Web")), root10)

        print("== 不是 BMP：拒绝，不静默")
        text_path = os.path.join(work, "fake.bmp")
        with open(text_path, "wb") as handle:
            handle.write(b"not a bitmap at all")
        root_bad = os.path.join(work, "root_bad")
        code, out = run([ospt, "--oem-logo", text_path, "--root", root_bad, "--os-major", "6", "--os-minor", "1"])
        check("非 BMP 退出码非 0", code != 0, f"exit={code}")
        check("非 BMP 说清只认 .bmp", "BMP" in out, out[-300:])
        check("非 BMP 不留半成品", not os.path.isfile(os.path.join(root_bad, "Web", "Oemlogo.bmp")))

        print("== 图特别大：仍然铺，但提示会被缩放")
        big = os.path.join(work, "big.bmp")
        write_bmp(big, 600, 600)
        root_big = os.path.join(work, "root_big")
        code, out = run([ospt, "--oem-logo", big, "--root", root_big, "--os-major", "6", "--os-minor", "1"])
        check("大图退出码 0", code == 0, out[-300:])
        check("大图有「固定区域」提示", "固定区域" in out, out[-300:])
        check("大图仍然铺上了", os.path.isfile(os.path.join(root_big, "Web", "Oemlogo.bmp")))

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
