#!/usr/bin/env python3
"""sc_probe_deploy.py —— 在虚拟机里自动跑一遍 SC 封装，抓到部署画面并量成规格

这是**取证工具**，不进 CI（CI 机器没有 VMware、也不该跑别人的封装工具）。
它把模块 1 那套手工流程固化成脚本：

    1. 回滚到指定快照（干净母盘，SC 已解包在 C:\\sd）
    2. 写入只开目标模块的 scset.ini（[ScProcessBar.exe]/[ScColourPb.exe]/[Scpicm.exe] 的 show）
    3. 启动 Scpt.exe → Alt+R「开始封装」→ 轮询「封装成功」
    4. Alt+R「重启」（失败就退回 vmrun 软重启）→ 等部署画面出现
    5. 每 2 秒抓一张 MKS 截图，检测到进度条就停手
    6. 挑最像「部署进行中」的一帧，调 sc_frame_measure.build_spec 量成 spec JSON

用法：
    python tools/sc_probe_deploy.py --module colorBar --out work/dep/probe
        [--vmx D:/vmhost/Win10Fresh/Win10Fresh.vmx] [--snapshot pre-pack-sc]
        [--user dev] [--password ***] [--sc-dir C:\\sd]

依赖宿主机的 vmrun / vmcli（VMware Workstation 自带）。密码只从命令行/环境变量读，
不写进仓库。
"""
from __future__ import annotations

import argparse
import glob
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sc_frame_measure  # noqa: E402

VMWARE = os.environ.get("VMWARE_HOME", r"C:\Program Files (x86)\VMware\VMware Workstation")
VMRUN = os.path.join(VMWARE, "vmrun.exe")
VMCLI = os.path.join(VMWARE, "vmcli.exe")

# SC 的部署模块开关：module id → (ini 段名, 该段默认值)
MODULE_SECTIONS = {
    "grid": "ScProcessBar.exe",
    "colorBar": "ScColourPb.exe",
    "image": "Scpicm.exe",
    # 模块2 不是「画部署页」的那种：它是个独立进程，给部署期间所有窗体套 Win7 Aero 边框
    # （资源里的 Funz 是 RAR SFX，解出来是 TrueTransparency.exe + 皮肤）。所以它也有自己的
    # show= 键，只是没有版面可量 —— 这里同样按 show= 开关，抓到的帧人工比。
    "trueTrans": "TrueTrans.exe",
}


def log(path, message):
    line = f"[{time.strftime('%H:%M:%S')}] {message}"
    print(line, flush=True)
    with open(path, "a", encoding="utf-8") as handle:
        handle.write(line + "\n")


def run(args, timeout=180):
    try:
        proc = subprocess.run(
            args, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout
        )
        return proc.returncode, (proc.stdout or "") + (proc.stderr or "")
    except subprocess.TimeoutExpired:
        return -1, "TIMEOUT"


def vmrun(login, *args, timeout=180):
    return run([VMRUN] + list(login) + list(args), timeout=timeout)


def vmrun_spawn(login, *args):
    """启动虚拟机不要等 —— vmrun start 在无 GUI 会话里会一直挂到超时，
    以「guest 能不能应答」为准来判就绪，比等它的返回可靠。"""
    try:
        subprocess.Popen(
            [VMRUN] + list(login) + list(args),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            stdin=subprocess.DEVNULL,
        )
        return True
    except OSError:
        return False


def vmcli(vmx, *args, timeout=60):
    return run([VMCLI, vmx] + list(args), timeout=timeout)


def screenshot(vmx, path, timeout=40):
    """MKS 截图。vmcli 有时会返回成功但不写文件，所以用「文件存在且非空」判定。"""
    if os.path.exists(path):
        os.remove(path)
    vmcli(vmx, "MKS", "captureScreenshot", path.replace("/", "\\"), timeout=timeout)
    return os.path.exists(path) and os.path.getsize(path) > 1000


def send_key(vmx, sequence):
    return vmcli(vmx, "MKS", "sendKeySequence", sequence, timeout=40)


def write_scset(path, module, base_text):
    """把 base scset.ini 里三个模块的 show 改成只开目标那个，其余保持原默认。"""
    want = MODULE_SECTIONS[module]
    lines = []
    section = None
    for raw in base_text.replace("\r\n", "\n").split("\n"):
        stripped = raw.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            section = stripped[1:-1]
        if section in MODULE_SECTIONS.values() and stripped.startswith("show="):
            lines.append("show=1" if section == want else "show=0")
            continue
        lines.append(raw)
    text = "\r\n".join(lines)
    # SC 用 ANSI(GBK) 读 ini
    with open(path, "wb") as handle:
        handle.write(text.encode("gbk", "replace"))
    return path


def push_guest_driver(login, vmx, sc_dir, work, commands, step):
    """把 guest 侧驱动脚本 + 命令表推进去并执行。

    为什么用 guest 内的 PowerShell 而不是宿主 MKS 发键：SC 的页签是自绘按钮，
    键盘摸不到；而「开始封装」在第五个页签上。guest 里的 mouse_event 按窗口客户区
    坐标点击是有效的（实测把页签从「当前系统」切到了「系统封装」）。
    """
    driver = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sc_guest_driver.ps1")
    staged = os.path.join(work, "sc_guest_driver.ps1")
    with open(driver, encoding="utf-8") as handle:
        source = handle.read()
    # PowerShell 5.1 读无 BOM 的 UTF-8 会把中文读坏（仓库里的 .ps1 一律写成 UTF-8 with BOM）
    with open(staged, "w", encoding="utf-8-sig", newline="\r\n") as handle:
        handle.write(source)

    cmd_path = os.path.join(work, "sc_driver.cmd")
    # 命令表里带中文（BTN 开始封装 / BTN 确定）。PowerShell 5.1 的 Get-Content 对
    # 无 BOM 的文件按 ANSI(GBK) 解码，UTF-8 写进去会被读成乱码，
    # 于是按文字找按钮永远 NOT_FOUND —— 所以这份也要带 BOM。
    with open(cmd_path, "w", encoding="utf-8-sig", newline="") as handle:
        handle.write("\r\n".join(commands) + "\r\n")

    for local, remote in (
        (staged, sc_dir + r"\sc_guest_driver.ps1"),
        (cmd_path, sc_dir + r"\sc_driver.cmd"),
    ):
        code, out = vmrun(login, "-T", "ws", "copyFileFromHostToGuest", vmx, local, remote, timeout=180)
        step(f"  推 {os.path.basename(local)} rc={code} {out.strip()[:120]}")

    code, out = vmrun(
        login, "-T", "ws", "runProgramInGuest", vmx, "-interactive",
        r"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe",
        "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", sc_dir + r"\sc_guest_driver.ps1",
        timeout=240,
    )
    step(f"  驱动 rc={code} {out.strip()[:160]}")

    log_file = os.path.join(work, "sc_win.txt")
    code, out = vmrun(
        login, "-T", "ws", "copyFileFromGuestToHost", vmx, sc_dir + r"\sc_win.txt", log_file, timeout=180
    )
    if os.path.exists(log_file):
        with open(log_file, encoding="utf-8-sig", errors="replace") as handle:
            for line in handle:
                step("    " + line.strip())
    return code == 0


def _last_driver_found(work, needle):
    """驱动结果里最后一条 `<命令> -> ...` 是不是真找到了东西（不是 NOT_FOUND / TIMEOUT）。"""
    path = os.path.join(work, "sc_win.txt")
    if not os.path.exists(path):
        return False
    last = None
    with open(path, encoding="utf-8-sig", errors="replace") as handle:
        for line in handle:
            if line.strip().startswith(needle):
                last = line.strip()
    return bool(last) and "NOT_FOUND" not in last and "TIMEOUT" not in last


def looks_like_deploy_screen(bmp):
    """部署界面判据（三条同时成立才算）：

    1. 进度条贴在屏幕底部（topPer10000 ≥ 8000）且很薄（≤ 4% 屏高）
       —— SC 主界面的蓝色导航条也会满足「满宽单色带」，但它在中上部、且很厚；
    2. 画面里没有大面积纯白（主界面是白底窗口）；
    3. 画面以深蓝为主（部署背景是径向渐变的深蓝）。
    """
    try:
        image, pixels, width, height = sc_frame_measure.load(bmp)
        spec, _ = sc_frame_measure.build_spec(bmp)
    except Exception:  # noqa: BLE001
        return False, None
    if spec is None:
        return False, None
    bar = spec["bar"]
    if bar["topPer10000"] < 8000 or bar["heightPer10000"] > 400:
        return False, None

    white = 0
    total = 0
    for y in range(0, height, 7):
        for x in range(0, width, 7):
            c = pixels[x, y]
            total += 1
            if c[0] > 200 and c[1] > 200 and c[2] > 200:
                white += 1
    if total and white * 100 / total > 5:
        return False, None

    # 深蓝：蓝通道明显高于红通道
    blueish = 0
    for y in range(0, height, 9):
        for x in range(0, width, 9):
            c = pixels[x, y]
            if c[2] > c[0] + 30:
                blueish += 1
    sampled = len(range(0, height, 9)) * len(range(0, width, 9))
    if sampled and blueish * 100 / sampled < 80:
        return False, None
    return True, spec


def keep_guest_awake(login, vmx, sc_dir, work, step):
    """关掉 guest 的睡眠。

    为什么要做：SC 封装一跑就是一两分钟起步，等 sysprep 的间隙里 guest 会按电源计划
    自己进 S1（vmware.log 里是 `PACI: PMAccessPM got ACPI S1 request` + `SUSPEND: Start suspend`），
    从宿主看就是「卡死」——vmrun 的复制与执行全部静默失败。快照还原不会带着这个设置，
    所以每次探测都在 guest 就绪后重新关一遍，而不是指望上一次改的还在。
    """
    bat = os.path.join(work, "nosleep.bat")
    with open(bat, "w", encoding="utf-8", newline="") as handle:
        handle.write(
            "\r\n".join([
                "@echo off",
                # 0 = 从不停：待机、休眠、关屏；顺带把「无人参与睡眠」与混合睡眠也关掉，
                # 否则无人参与睡眠到点仍然会睡。
                "powercfg /change standby-timeout-ac 0",
                "powercfg /change hibernate-timeout-ac 0",
                "powercfg /change monitor-timeout-ac 0",
                "powercfg /setacvalueindex SCHEME_CURRENT SUB_SLEEP UNATTENDEDSLEEPID 0",
                "powercfg /setacvalueindex SCHEME_CURRENT SUB_SLEEP HYBRIDSLEEP 0",
                "powercfg /setactive SCHEME_CURRENT",
                # 回读一次，把整段查询结果写进日志：不要去 findstr "AC"，
                # 中文系统里那一行是「当前交流电源设置索引」，字面上根本没有 AC。
                'powercfg /query SCHEME_CURRENT SUB_SLEEP STANDBYIDLE > '
                + sc_dir + r"\nosleep.txt 2>&1",
            ]) + "\r\n"
        )
    remote = sc_dir + r"\nosleep.bat"
    code, out = vmrun(login, "-T", "ws", "copyFileFromHostToGuest", vmx, bat, remote, timeout=180)
    if code != 0:
        step(f"  推 nosleep.bat 失败 rc={code} {out.strip()[:120]}")
        return
    vmrun(login, "-T", "ws", "runProgramInGuest", vmx,
          r"C:\Windows\System32\cmd.exe", "/c " + remote, timeout=120)
    readback = os.path.join(work, "nosleep.txt")
    code, out = vmrun(login, "-T", "ws", "copyFileFromGuestToHost", vmx,
                      sc_dir + r"\nosleep.txt", readback, timeout=180)
    if code == 0 and os.path.exists(readback):
        with open(readback, encoding="gbk", errors="replace") as handle:
            text = handle.read()
        # 输出的最后两行是「当前交流电源设置索引 / 当前直流电源设置索引」，
        # 先把所有 8 位十六进制值捞出来，倒数第二个就是交流（AC）那一项。
        values = re.findall(r"0x([0-9a-fA-F]{8})", text)
        if len(values) >= 2:
            seconds = int(values[-2], 16)
            step(f"  交流电源待机超时 = {seconds} 秒（{values[-2]}）"
                 + ("，已从不停机" if seconds == 0 else "，仍然会睡"))
        else:
            step("  睡眠设置已发，但回读里没有可用的数值")
    else:
        step("  睡眠设置已发，但没回读到当前值")


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("--module", required=True, choices=sorted(MODULE_SECTIONS))
    parser.add_argument("--out", required=True, help="工作目录（截帧 + spec 都落这里）")
    parser.add_argument("--vmx", default=r"D:/vmhost/Win10Fresh/Win10Fresh.vmx")
    parser.add_argument("--snapshot", default="pre-pack-sc")
    parser.add_argument("--user", default="dev")
    parser.add_argument("--password", default=os.environ.get("SC_PROBE_PASSWORD", ""))
    parser.add_argument("--sc-dir", default=r"C:\sd")
    parser.add_argument(
        "--langs",
        default=r"D:/ScRework/work/rsrc2/LANGS_SCCHS.bin",
        help="SC 的语言包（缺它会弹 Error: Missing language pack!）；不放进仓库是因为它是 SC 的资源文件",
    )
    parser.add_argument("--base-ini", default="")
    parser.add_argument("--max-frames", type=int, default=160)
    parser.add_argument(
        "--manual-pack",
        action="store_true",
        help="不驱动 SC 界面：等人手点「开始封装」+「确定」，脚本只负责等待与抓帧",
    )
    args = parser.parse_args(argv)

    os.makedirs(args.out, exist_ok=True)
    log_path = os.path.join(args.out, "probe.log")
    open(log_path, "w", encoding="utf-8").close()
    login = ["-gu", args.user, "-gp", args.password]

    def step(message):
        log(log_path, message)

    step(f"模块 {args.module} → {MODULE_SECTIONS[args.module]}")

    # 1. 回滚快照（回滚要求虚拟机关机，先停）
    step("确保虚拟机关机后回滚快照")
    code, out = vmrun(login, "-T", "ws", "stop", args.vmx, "hard", timeout=180)
    step(f"  stop rc={code} {out.strip()[:200]}")
    time.sleep(6)
    code, out = vmrun(login, "-T", "ws", "revertToSnapshot", args.vmx, args.snapshot, timeout=240)
    step(f"  revert rc={code} {out.strip()[:200]}")

    # 2. 启动 + 等 Tools
    step("启动虚拟机（不等返回，以 guest 应答为准）")
    vmrun_spawn(login, "-T", "ws", "start", args.vmx)
    ready = False
    for attempt in range(30):
        time.sleep(10)
        code, out = vmrun(login, "-T", "ws", "listProcessesInGuest", args.vmx, timeout=60)
        if "Process list" in out or "pid=" in out:
            ready = True
            step(f"  guest 就绪（第 {attempt + 1} 次探测，{ (attempt+1)*10 }s）")
            break
        if attempt % 3 == 0:
            step(f"  探测 {attempt + 1}: {out.strip()[:80]}")
    if not ready:
        step("  !! guest 一直没就绪，后面的步骤大概率也要失败")
    time.sleep(10)
    keep_guest_awake(login, args.vmx, args.sc_dir, args.out, step)

    # 2.5 语言包：还原快照会把它带走，所以每次探测都补一次。
    #     推完必须回读一次目录 —— copyFileFromHostToGuest 会返回 0 但什么都没写
    #     （guest 睡着时就是这毛病），不回读就等于在赌。
    #     SC 按系统 UI 语言挑 LANGS_<tag>，手头只有 SCCHS/SCCHT/SCEN 三个变体，
    #     三个一起推，省得猜它要哪一个。
    langs = []
    if args.langs and os.path.exists(args.langs):
        langs = sorted(glob.glob(os.path.join(os.path.dirname(args.langs), "LANGS*.bin"))) or [args.langs]
    if langs:
        for path in langs:
            code, out = vmrun(
                login, "-T", "ws", "copyFileFromHostToGuest", args.vmx, path,
                args.sc_dir + "\\" + os.path.basename(path), timeout=180,
            )
            step(f"补语言包 {os.path.basename(path)} rc={code} {out.strip()[:80]}")
        listing = os.path.join(args.out, "sd_list.txt")
        # ── 真正决定成败的一步 ──
        # SC 自己的日志（`%windir%\Temp\~ScLog\ScDeploy*.log`）把原因写得很清楚：
        #   [CmdLine] /Deploy
        #   LangsPath:                       ← 空的
        #   然后每一条基础信息前面都挂一句 Error: Missing language pack!
        # 12-02 那次能用的现场留下的是 `apppatch\Scchs.sc`，抓下来是**纯 GBK 文本**；
        # 而资源里的 LANGS_*.bin 是 UTF-16LE。直接改名丢过去，SC 按 ANSI 读到的
        # 是一堆 \x00，认定语言包缺失，于是部署界面每句话都变成那句错误。
        # 所以：先转码成 GBK，再放到 %windir%\AppPatch\Scchs.sc。
        for path in langs:
            with open(path, "rb") as handle:
                raw = handle.read()
            try:
                text = raw.decode("utf-16")
            except UnicodeDecodeError:
                text = raw.decode("gbk", "replace")
            text = text.lstrip("\ufeff")
            stem = os.path.basename(path)[6:-4].capitalize()
            with open(os.path.join(args.out, stem + ".sc"), "wb") as handle:
                handle.write(text.encode("gbk", "replace"))
        for path in langs:
            stem = os.path.basename(path)[6:-4].capitalize()
            ansi_src = os.path.join(args.out, stem + ".sc")
            code, out = vmrun(
                login, "-T", "ws", "copyFileFromHostToGuest", args.vmx, ansi_src,
                args.sc_dir + "\\" + stem + ".sc", timeout=180,
            )
            step(f"  推 {stem}.sc（GBK）rc={code}")
        script = "\r\n".join([
            "@echo off",
            "if not exist %windir%\\AppPatch md %windir%\\AppPatch",
        ] + [
            f"copy /y {args.sc_dir}\\" + os.path.basename(path)[6:-4].capitalize() + ".sc "
            "%windir%\\AppPatch\\" + os.path.basename(path)[6:-4].capitalize() + ".sc"
            for path in langs
        ] + [
     "dir /b %windir%\\AppPatch\\Sc*.sc > C:\\sd\\langcheck.txt 2>&1",
     # Scpt 的字符串里 'ScL.ini' 紧挨着 'LangsPath_User:' —— 它先看用户自己放的
     # 语言包（%windir%\\ScData\\Langs\\ScL.ini），没有再退回 AppPatch\\Scchs.sc。
     # 部署组件 ScColourPb.exe 读的也正是 `%windir%\\ScData\\Langs\\ScL.ini`，
     # 所以这条路两头都对得上，两个位置都放一份。
     "if not exist %windir%\\ScData md %windir%\\ScData",
     "if not exist %windir%\\ScData\\Langs md %windir%\\ScData\\Langs",
     "copy /y " + args.sc_dir + "\\Scchs.sc %windir%\\ScData\\Langs\\ScL.ini",
     "dir /b %windir%\\ScData\\Langs >> C:\\sd\\langcheck.txt 2>&1",
     "dir /b " + args.sc_dir + " >> C:\\sd\\langcheck.txt 2>&1",
 ]) + "\r\n"
        host_bat = os.path.join(args.out, "install_langs.bat")
        with open(host_bat, "w", encoding="utf-8", newline="") as handle:
            handle.write(script)
        vmrun(login, "-T", "ws", "copyFileFromHostToGuest", args.vmx, host_bat,
              args.sc_dir + r"\install_langs.bat", timeout=180)
        vmrun(login, "-T", "ws", "runProgramInGuest", args.vmx,
              r"C:\Windows\System32\cmd.exe",
              "/c " + args.sc_dir + r"\install_langs.bat", timeout=120)
        code, out = vmrun(
            login, "-T", "ws", "copyFileFromGuestToHost", args.vmx,
            args.sc_dir + r"\langcheck.txt", listing, timeout=180,
        )
        if code == 0 and os.path.exists(listing):
            with open(listing, encoding="gbk", errors="replace") as handle:
                names = [line.strip() for line in handle if line.strip()]
            found = [name for name in names if name.upper().endswith(".SC")]
            has_exe = any(name.lower() == "scpt.exe" for name in names)
            step(f"  AppPatch 里的语言包 {found or '没有'}；"
                 f"Scpt.exe {'在' if has_exe else '不在'}")
        else:
            step("  !! 没能回读 guest 里的语言包清单")
    else:
        step(f"!! 没找到语言包 {args.langs}，SC 点开始封装会弹 Missing language pack")

    # 3. 写 scset.ini 并推过去
    base_ini = args.base_ini
    if not base_ini:
        step("没有给 --base-ini，用仓库里的默认模板")
        base_ini = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sc_probe_scset.default.ini")
    with open(base_ini, encoding="utf-8") as handle:
        base_text = handle.read()
    local_ini = os.path.join(args.out, "scset.ini")
    write_scset(local_ini, args.module, base_text)
    step(f"已生成 {local_ini}（只开 {MODULE_SECTIONS[args.module]}）")

    step("推 scset.ini 到 guest")
    code, out = vmrun(
        login, "-T", "ws", "copyFileFromHostToGuest", args.vmx, local_ini,
        args.sc_dir + r"\scset.ini", timeout=180,
    )
    step(f"  copy rc={code} {out.strip()[:200]}")

    # 4. 启动 SC → 切到「系统封装」页签 → 点「开始封装」
    step("启动 Scpt.exe")
    vmrun(login, "-T", "ws", "runProgramInGuest", args.vmx, "-interactive",
          args.sc_dir + r"\Scpt.exe", timeout=120)
    time.sleep(18)
    if args.manual_pack:
        # 这条路径是给「自绘按钮点不准」兜底的：SC 的页签/按钮全是自绘控件，
        # 靠坐标点很容易差几像素就点不动，而人手点一下是秒级的。
        # 脚本负责其余全部环节（等 sysprep、等重启、抓帧、量参数）。
        step("  --manual-pack：请在虚拟机里手动点「开始封装」→「确定」，脚本在这里等")
        push_guest_driver(
            login, args.vmx, args.sc_dir, args.out, ["FOCUS", "TAB 4", "SLEEP 800"], step
        )
    else:
        # 按控件文字点，不猜坐标：DUMP 出来「开始封装(&R)」是真实的子窗口
        # （TMlSkinButton，屏幕 1114,637 110x36），确认框是 TAppMsgForm 480x242，
        # 里面「确定(&K)」/「取消(&E)」也是真实子窗口，各 240x51。
        step("切到「系统封装」页签，按文字点「开始封装」")
        push_guest_driver(
            login, args.vmx, args.sc_dir, args.out,
            ["TAB 4", "SLEEP 1500", "FOCUS", "BTN 开始封装", "SLEEP 1200",
             "WAIT TAppMsgForm 20000", "BTN 确定"],
            step,
        )
        time.sleep(3)

    # 5. 等封装跑完
    #    实测三次：点完「确定」以后 SC 大约 4 分钟走完 13 步，然后停在
    #    「关机/重启」那一页等**人**点按钮（自绘按钮 + 此时 guest 工具已废，
    #    我们点不动）。所以别去判「画面稳没稳」—— 屏幕上一直有动画在动，
    #    120 秒的静止判据一次都没触发过。直接按时间等，再由宿主硬重启。
    step("等封装跑完（固定 5 分钟；期间每 30 秒存一张过程帧）")
    started = time.time()
    index = 0
    while time.time() - started < 300:
        time.sleep(30)
        shot = os.path.join(args.out, f"pack_{index:02d}.png")
        index += 1
        screenshot(args.vmx, shot)
        step(f"  {int(time.time() - started)}s → {os.path.basename(shot)}")

    # 6. 重启（宿主这边硬重启；generalize 已经跑完，起来就是部署阶段）
    step("重启虚拟机（stop hard → start）")
    vmrun(login, "-T", "ws", "stop", args.vmx, "hard", timeout=180)
    time.sleep(8)
    vmrun_spawn(login, "-T", "ws", "start", args.vmx)

    # 6.5 抓部署画面
    step("盯屏抓部署界面（最长 8 分钟，画面一变就存一帧）")
    frames = []
    first = None
    started = time.time()
    previous = None
    index = 0
    while time.time() - started < 480:
        shot = os.path.join(args.out, f"f{index:03d}.png")
        if not screenshot(args.vmx, shot):
            time.sleep(1.0)
            continue
        index += 1
        with open(shot, "rb") as handle:
            digest = hashlib.md5(handle.read()).hexdigest()
        if digest == previous:
            os.remove(shot)
            time.sleep(1.0)
            continue
        previous = digest
        ok, spec = looks_like_deploy_screen(shot)
        percent = f"（像部署界面，{spec['bar']['fillPercent']}%）" if ok else ""
        step(f"  {int(time.time() - started)}s：画面变了{percent} → {os.path.basename(shot)}")
        if ok:
            frames.append(shot)
            if first is None:
                first = shot
        if len(frames) >= 12:
            break
        time.sleep(1.0)

    if not frames:
        if args.module == "trueTrans":
            # TrueTrans 不画部署页（它只给窗体套边框），所以「满宽底栏」这条判据
            # 本来就不该命中。画面都留在目录里，人工看 f*.png。
            step("TrueTrans 不画底栏：抓到的画面都留在目录里，人工比对 Aero 边框")
            return 0
        step("!! 没抓到被认成部署界面的帧；变过的画面都留在目录里，看 f*.png 判断")
        return 1

    # 7. 量成规格
    spec, error = sc_frame_measure.build_spec(found)
    spec_path = os.path.join(args.out, f"spec_{args.module}.json")
    with open(spec_path, "w", encoding="utf-8") as handle:
        json.dump(spec, handle, ensure_ascii=False, indent=2)
    step(f"规格已写入 {spec_path}")
    step(f"用帧 {os.path.basename(found)}，抓到的部署帧 {len(frames)} 张")
    return 0


if __name__ == "__main__":
    sys.exit(main())
