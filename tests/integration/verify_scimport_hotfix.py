#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""SC 配置导入（设置段 + .sc 归档）与补丁安装（--hotfix）的验收。

用法：python tests/integration/verify_scimport_hotfix.py <ospt.exe>

依据（D:\\dev\\scpt 12 月重构源码，只读参考）：
  - Scset.ini 设置段映射到 osp::config::Config（scpt/config/model.py）
  - .sc 是带口令的 PKZIP（ZipCrypto）归档（scpt/config/archive.py）
  - 补丁安装扫描 .msu/.cab/.exe 并拼 dism /online 或 /image 命令（scpt/modules/hotfix.py）
"""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8")

HERE = Path(__file__).resolve().parent
FIXTURES = HERE / "fixtures"


class Checker:
    def __init__(self) -> None:
        self.total = 0
        self.failed = 0

    def check(self, name: str, condition: bool, detail: str = "") -> None:
        self.total += 1
        if condition:
            print(f"  PASS  {name}" + (f"  ({detail})" if detail else ""))
        else:
            self.failed += 1
            print(f"  FAIL  {name}" + (f"  ({detail})" if detail else ""))


def run(exe: Path, args: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(exe)] + args,
        cwd=str(cwd) if cwd else None,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )


def main() -> int:
    if len(sys.argv) < 2:
        print("用法: verify_scimport_hotfix.py <ospt.exe>")
        return 2
    exe = Path(sys.argv[1]).resolve()
    if not exe.exists():
        print(f"找不到可执行文件: {exe}")
        return 2

    checks = Checker()
    work = Path(tempfile.mkdtemp(prefix="osp-scimport-"))
    try:
        print("== SC 配置导入（.ini 设置段 + .sc 归档）")
        ini_out = work / "from_ini.json"
        sc_out = work / "from_sc.json"
        r1 = run(exe, ["--import-sc", str(FIXTURES / "scset_sample.ini"), "--out", str(ini_out)])
        checks.check("--import-sc Scset.ini 退出码 0", r1.returncode == 0, f"rc={r1.returncode}")
        checks.check("输出含 RESULT: OK", "RESULT: OK" in r1.stdout, r1.stdout[-200:])
        checks.check("VKPBIZBE 红线有警告", "VKPBIZBE" in r1.stdout)

        r2 = run(exe, ["--import-sc", str(FIXTURES / "scdata_sample.sc"), "--out", str(sc_out)])
        checks.check("--import-sc .sc 退出码 0", r2.returncode == 0, f"rc={r2.returncode}")
        checks.check("输出标明 ZipCrypto 归档", "ZipCrypto" in r2.stdout)

        checks.check("ini 与 .sc 两种输入产物一致",
                     ini_out.exists() and sc_out.exists() and ini_out.read_bytes() == sc_out.read_bytes())

        cfg = json.loads(ini_out.read_text(encoding="utf-8"))
        checks.check("FullName/OrgName 映射", cfg["systemInfo"]["registeredName"] == "TestUser"
                     and cfg["systemInfo"]["registeredOrg"] == "TestOrg")
        checks.check("PcnameType=1 -> prefixRandom", cfg["systemInfo"]["computerNameMode"] == "prefixRandom")
        checks.check("Delphi 颜色转换 $00FF8000 -> #0080FF",
                     cfg["deploy"]["fontColor"] == "#0080FF",
                     cfg["deploy"]["fontColor"])
        checks.check("模块样式 grid 文字高亮色 #EC6026",
                     cfg["deploy"]["moduleStyles"].get("grid", {}).get("fontHotColor") == "#EC6026")
        checks.check("自动创建用户来自 UserList", cfg["deploy"]["autoCreateUser"] is True
                     and cfg["deploy"]["userName"] == "alice")
        checks.check("任务 5 条", len(cfg["runPlan"]) == 5, str(len(cfg["runPlan"])))
        checks.check("%SCU% 任务转为 usbDrive", cfg["runPlan"][0]["searchScope"] == "usbDrive"
                     and cfg["runPlan"][0]["target"] == "setup.exe")
        checks.check("Tasklist2 落到 install 阶段", cfg["runPlan"][1]["phase"] == "install")
        checks.check("任务第 5 列=1 → 善后删文件", cfg["runPlan"][2]["cleanup"] == "deleteFile")
        checks.check("任务第 1 列=2 → deleteFile 类型", cfg["runPlan"][4]["type"] == "deleteFile")

        # 实机 Scpt.exe 导出的 .sc 是 flag 0x000f + data descriptor 的布局
        dd_out = work / "from_dd.json"
        r2b = run(exe, ["--import-sc", str(FIXTURES / "scdata_descriptor.sc"), "--out", str(dd_out)])
        checks.check("data-descriptor 布局 .sc 可导入", r2b.returncode == 0 and dd_out.exists())
        checks.check("两种 .sc 布局产物一致",
                     dd_out.exists() and dd_out.read_bytes() == ini_out.read_bytes())
        checks.check("Sysprep 设置映射", cfg["sysprep"]["uninstallDrivers"] is True
                     and cfg["sysprep"]["perServerLicensing"] is True
                     and cfg["sysprep"]["maxConnections"] == 12)

        # 导入的配置能继续生成运行计划（动态盘符命令真的落到驱动器表上）
        run_dir = work / "run"
        r3 = run(exe, ["--gen-runplan", str(ini_out), "--out", str(run_dir),
                       "--drives", str(FIXTURES / "m4_drives.json")])
        checks.check("导入配置可生成运行计划", r3.returncode == 0, f"rc={r3.returncode}")
        plan_path = run_dir / "runplan.json"
        checks.check("runplan.json 落盘", plan_path.exists())
        if plan_path.exists():
            plan = json.loads(plan_path.read_text(encoding="utf-8"))
            commands = [t.get("commandLine", "") for p in plan.get("phases", []) for t in p.get("tasks", [])]
            checks.check("动态盘符命令出现在计划里",
                         any("setup.exe /silent" in c for c in commands), str(commands[:4]))
            checks.check("裸命令任务出现在计划里", any("cmd /c devmgmt.msc" in c for c in commands))

        # 空文件必须失败（不能静默导入空配置）
        empty = work / "empty.ini"
        empty.write_text("   \r\n", encoding="utf-8")
        r4 = run(exe, ["--import-sc", str(empty)])
        checks.check("空配置文件退出码 1", r4.returncode == 1, f"rc={r4.returncode}")

        print("== 补丁安装（--hotfix）")
        patch_dir = work / "patches"
        patch_dir.mkdir()
        (patch_dir / "KB1.msu").write_bytes(b"x")
        (patch_dir / "KB2.cab").write_bytes(b"y")
        (patch_dir / "setup.exe").write_bytes(b"z")
        (patch_dir / "readme.txt").write_text("not a patch", encoding="utf-8")

        h1 = run(exe, ["--hotfix", str(patch_dir), "--dry-run"])
        checks.check("--hotfix --dry-run 退出码 0", h1.returncode == 0, f"rc={h1.returncode}")
        checks.check("只列出 3 个补丁", "3 个补丁" in h1.stdout, h1.stdout[:200])
        checks.check("不扫描 .txt", "readme.txt" not in h1.stdout)
        checks.check("在线 DISM 命令行", h1.stdout.count("/online /add-package /packagepath:") == 3)
        checks.check("按文件名排序", h1.stdout.find("KB1.msu") < h1.stdout.find("KB2.cab") < h1.stdout.find("setup.exe"))
        checks.check("dry-run 不执行", "RESULT: DRY-RUN OK" in h1.stdout)

        h2 = run(exe, ["--hotfix", str(patch_dir), "--image", r"W:\mount", "--dry-run"])
        checks.check("离线 /image 命令行", h2.returncode == 0 and h2.stdout.count(r'/image:"W:\mount"') == 3,
                     h2.stdout[:200])

        missing = run(exe, ["--hotfix", str(work / "no-such-dir"), "--dry-run"])
        checks.check("不存在的目录退出码 1", missing.returncode == 1, f"rc={missing.returncode}")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print()
    if checks.failed == 0:
        print(f"RESULT: ALL PASSED  ({checks.total} checks)")
        return 0
    print(f"RESULT: FAILED  ({checks.failed}/{checks.total} failed)")
    return 1


if __name__ == "__main__":
    sys.exit(main())
