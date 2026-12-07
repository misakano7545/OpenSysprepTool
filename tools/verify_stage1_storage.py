"""工序 1（改 IDE 控制器 → 标准存储控制器兜底）验收

用法: python tools/verify_stage1_storage.py <ospt.exe>

为什么要有这个脚本：这一格的落点是「往临界设备库补哪几条」，而**补哪几条取决于
目标映像里真有哪些标准存储驱动**。三种写法只有一种是对的：

  · 写死 storahci + stornvme（旧实现）→ Win7 上 stornvme 根本不存在，写了照样 0x7B
  · 只补 0106/0108 → 厂商 RAID（0104）与 IDE（0101）机器搬家还是起不来
  · 按映像里的 .sys 生成，且认离线映像 → 这份脚本验的就是它

做法：造几个只含 System32\\drivers\\*.sys 的假映像根，跑 `--stage-check --root`，
断言「目标（本机/离线）」「识别到的驱动」「待建条目」三样都跟预期一致。
不写任何注册表 —— 只读预览这条路本来就不碰。
"""

import os
import shutil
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


def run(args, timeout=180):
    proc = subprocess.run(args, capture_output=True, encoding="utf-8", errors="replace", timeout=timeout)
    return proc.returncode, (proc.stdout or "") + (proc.stderr or "")


def make_image(root, drivers, with_system_hive=False):
    drv = os.path.join(root, "System32", "drivers")
    os.makedirs(drv, exist_ok=True)
    for name in drivers:
        with open(os.path.join(drv, name), "wb") as handle:
            handle.write(b"stub")
    if with_system_hive:
        cfg = os.path.join(root, "System32", "config")
        os.makedirs(cfg, exist_ok=True)
        with open(os.path.join(cfg, "SYSTEM"), "wb") as handle:
            handle.write(b"not a real hive")


def stage1_section(out):
    """从 --stage-check 的输出里截出工序 1 那一段，后面几条工序会干扰断言。"""
    start = out.find("[1] 工序 1")
    if start < 0:
        return ""
    end = out.find("[2] 工序 3")
    return out[start : end if end > start else len(out)]


def main():
    ospt = sys.argv[1] if len(sys.argv) > 1 else r"build\bin\Release\ospt.exe"
    work = tempfile.mkdtemp(prefix="osp_stage1_")
    try:
        print("== Win8+ 的映像（storahci + pciide + stornvme，有 SYSTEM hive）")
        win10 = os.path.join(work, "img10")
        make_image(win10, ["storahci.sys", "stornvme.sys", "pciide.sys"], with_system_hive=True)
        code, out = run([ospt, "--stage-check", "--root", win10])
        block = stage1_section(out)
        check("退出码 0", code == 0, out[-300:])
        check("判成写离线映像", "离线" in block, block)
        check("识别出三个驱动", "IDE=pciide" in block and "AHCI=storahci" in block and "NVMe=stornvme" in block, block)
        for entry in ("pci#cc_0101", "pci#cc_0104", "pci#cc_0106", "pci#cc_0108"):
            check(f"待建 {entry}", entry in block, block)
        check("0104/0106 都指向 storahci", block.count("→ storahci") == 2, block)

        print("== Win7 的映像（msahci + pciide，没有 SYSTEM hive）")
        win7 = os.path.join(work, "img7")
        make_image(win7, ["msahci.sys", "pciide.sys"])
        code, out = run([ospt, "--stage-check", "--root", win7])
        block = stage1_section(out)
        check("退出码 0", code == 0, out[-300:])
        check("没有 SYSTEM hive 时判成写本机", "写本机" in block, block)
        check("AHCI 认成 msahci（不是 storahci）", "AHCI=msahci" in block, block)
        check("NVMe 认成没有", "NVMe=-" in block, block)
        check("不补 0108", "pci#cc_0108" not in block, block)
        check("0104/0106 都指向 msahci", block.count("→ msahci") == 2, block)

        print("== 只有 NVMe 驱动的映像（无 AHCI、无 IDE）")
        nvme = os.path.join(work, "imgnvme")
        make_image(nvme, ["stornvme.sys"])
        code, out = run([ospt, "--stage-check", "--root", nvme])
        block = stage1_section(out)
        check("退出码 0", code == 0, out[-300:])
        check("只补 0108", "pci#cc_0108" in block and "pci#cc_0106" not in block, block)
        check("AHCI 认成没有", "AHCI=-" in block, block)

        print("== 不是系统目录（没有 System32\\drivers）")
        empty = os.path.join(work, "empty")
        os.makedirs(empty, exist_ok=True)
        code, out = run([ospt, "--stage-check", "--root", empty])
        block = stage1_section(out)
        check("退出码 0（「无法判断」不是失败）", code == 0, out[-300:])
        check("明说无法判断", "无法判断" in block, block)
        check("一条待建都不列", "待建 " not in block, block)
        check("新建数为 0", "需新建 0 条" in block, block)

        print("== 本机（不传 --root）")
        code, out = run([ospt, "--stage-check"])
        block = stage1_section(out)
        check("退出码 0", code == 0, out[-300:])
        check("目标是本机 HKLM", "本机" in block, block)
        check("打出目标驱动三件套", "IDE=" in block and "AHCI=" in block and "NVMe=" in block, block)
        check("说明 0107/0180 为什么不补", "0107" in block and "依据不足" in block, block)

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
