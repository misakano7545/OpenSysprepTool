"""在 guest 里跑一段驱动命令表，把结果拉回来打印。

用法：
    python tools/sc_guestcmd.py --out work/probe_cb --cmd "TAB 4" --cmd "DUMP"

为什么单独做成一条：探测脚本跑一次要十几分钟，调坐标/调按键时只想跑「点两下看看」
这一段。SC 的页签与按钮是自绘控件，宿主 MKS 发键摸不到，必须走 guest 内的
mouse_event / SendKeys。
"""
from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sc_probe_deploy as probe  # noqa: E402


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="work/probe_guest")
    parser.add_argument("--vmx", default=r"D:/vmhost/Win10Fresh/Win10Fresh.vmx")
    parser.add_argument("--user", default="dev")
    parser.add_argument("--password", default=os.environ.get("SC_PROBE_PASSWORD", "Osp2026Vm"))
    parser.add_argument("--sc-dir", default=r"C:\sd")
    parser.add_argument("--cmd", action="append", default=[], help="一条驱动命令，可重复")
    args = parser.parse_args(argv)

    os.makedirs(args.out, exist_ok=True)
    login = ["-gu", args.user, "-gp", args.password]

    def step(message):
        print(message, flush=True)

    commands = args.cmd or ["DUMP"]
    probe.push_guest_driver(login, args.vmx, args.sc_dir, args.out, commands, step)

    raw = os.path.join(args.out, "sc_win.txt")
    if not os.path.exists(raw):
        print("!! 没有拿回 sc_win.txt")
        return 1
    with open(raw, encoding="utf-8-sig", errors="replace") as handle:
        for line in handle.read().splitlines():
            if line.strip():
                print(line)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
