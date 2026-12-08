"""盯着 SC 自己的运行日志，看它到底停在哪一步。

为什么要有这个：封装跑不起来时，界面上只会给一句 "Error: Missing language pack!"，
而这句话跟真正卡住的环节未必对得上。SC 自己在 `%windir%\\Temp\\~ScLog\\ScRun*.log`
里按步骤写日志（`ReadSysinfo` / `LangsPath:` / `Create new datafile` / `Load Controls` …），
那份日志才是权威。

用法（虚拟机要先在跑、C:\\sd 里已有 Scpt.exe 与 scset.ini）：
    python tools/sc_probe_trace.py --out work/trace1
"""
from __future__ import annotations

import argparse
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sc_probe_deploy as probe  # noqa: E402

SC_LOG_DIR = r"C:\Windows\Temp\~ScLog"


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="work/trace")
    parser.add_argument("--vmx", default=r"D:/vmhost/Win10Fresh/Win10Fresh.vmx")
    parser.add_argument("--user", default="dev")
    parser.add_argument("--password", default=os.environ.get("SC_PROBE_PASSWORD", "Osp2026Vm"))
    parser.add_argument("--sc-dir", default=r"C:\sd")
    parser.add_argument("--seconds", type=int, default=150)
    parser.add_argument("--step", type=int, default=15)
    args = parser.parse_args(argv)

    os.makedirs(args.out, exist_ok=True)
    login = ["-gu", args.user, "-gp", args.password]

    def step(message):
        print(message, flush=True)

    # 回滚 → 启动 → 等就绪
    probe.vmrun(login, "-T", "ws", "stop", args.vmx, "hard", timeout=180)
    time.sleep(6)
    probe.vmrun(login, "-T", "ws", "revertToSnapshot", args.vmx, "pre-pack-sc", timeout=240)
    probe.vmrun_spawn(login, "-T", "ws", "start", args.vmx)
    for attempt in range(40):
        time.sleep(5)
        code, out = probe.vmrun(login, "-T", "ws", "listProcessesInGuest", args.vmx, timeout=60)
        if "Process list" in out or "pid=" in out:
            step(f"guest 就绪（{(attempt + 1) * 5}s）")
            break
    time.sleep(8)
    probe.keep_guest_awake(login, args.vmx, args.sc_dir, args.out, step)

    # 语言包 → scset.ini → 起 SC → 点开始封装 + 确定
    bat = os.path.join(args.out, "install_langs.bat")
    with open(bat, "w", encoding="utf-8", newline="") as handle:
        handle.write("\r\n".join([
            "@echo off",
            f"copy /y {args.sc_dir}\\LANGS_SCCHS.bin %windir%\\AppPatch\\Scchs.sc",
            f"copy /y {args.sc_dir}\\LANGS_SCCHS.bin {args.sc_dir}\\LANGS_SCCHS.bin",
        ]) + "\r\n")
    probe.vmrun(login, "-T", "ws", "copyFileFromHostToGuest", args.vmx, bat,
                args.sc_dir + r"\install_langs.bat", timeout=180)
    probe.vmrun(login, "-T", "ws", "runProgramInGuest", args.vmx,
                r"C:\Windows\System32\cmd.exe", "/c " + args.sc_dir + r"\install_langs.bat", timeout=120)

    ini = os.path.join(args.out, "scset.ini")
    if not os.path.exists(ini):
        step(f"!! 缺 {ini}，先让探测脚本生成一份")
        return 1
    probe.vmrun(login, "-T", "ws", "copyFileFromHostToGuest", args.vmx, ini,
                args.sc_dir + r"\scset.ini", timeout=180)
    probe.vmrun(login, "-T", "ws", "runProgramInGuest", args.vmx, "-interactive",
                args.sc_dir + r"\Scpt.exe", timeout=120)
    time.sleep(16)
    probe.push_guest_driver(
        login, args.vmx, args.sc_dir, args.out,
        ["TAB 4", "SLEEP 1500", "FOCUS", "BTN 开始封装", "SLEEP 1200",
         "WAIT TAppMsgForm 20000", "BTN 确定"],
        step,
    )

    # 每 --step 秒抓一次最新日志
    started = time.time()
    last = ""
    while time.time() - started < args.seconds:
        time.sleep(args.step)
        probe.vmrun(
            login, "-T", "ws", "runProgramInGuest", args.vmx,
            r"C:\Windows\System32\cmd.exe",
            "/c for %f in (" + SC_LOG_DIR + r"\*.log) do @type \"%f\" > C:\sd\latest.log",
            timeout=90,
        )
        stamp = time.strftime("%H%M%S")
        local = os.path.join(args.out, f"log_{stamp}.txt")
        code, out = probe.vmrun(
            login, "-T", "ws", "copyFileFromGuestToHost", args.vmx,
            args.sc_dir + r"\latest.log", local, timeout=180,
        )
        if code != 0 or not os.path.exists(local):
            step(f"  {int(time.time() - started)}s：日志拉不回来（{out.strip()[:60]}）")
            continue
        with open(local, encoding="gbk", errors="replace") as handle:
            text = handle.read()
        if text != last:
            step(f"  {int(time.time() - started)}s：日志有更新")
            for line in text.splitlines()[-14:]:
                if line.strip():
                    step("    " + line.strip())
            last = text
        else:
            step(f"  {int(time.time() - started)}s：日志没变")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
